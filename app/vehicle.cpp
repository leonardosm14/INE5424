/**
 * vehicle.cpp
 * INE5424
 *
 * The program every VM boots. A vehicle forks one process per component and
 * then acts as the vehicle's RCU, the gateway to the other machines. The same
 * program runs the RSUs, one per quadrant, and the central RSU.
 */

#include <sys/reboot.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <memory>
#include <thread>

#include "app/component.h"

namespace {

typedef Smart_Data<Protocol<>> Agent;

// How long each component runs once its clock is synchronised.
const unsigned int SECONDS = 20;
const std::uint32_t VELOCITY_PERIOD_US = 1000000;

const unsigned int RSU_FIRST_ID = 250;
const unsigned int RSU_COUNT = 4;
const unsigned int CENTRAL_ID = 254;

typedef std::unique_ptr<Component> (*Assembly)(unsigned int);

template <typename T>
std::unique_ptr<Component> assemble(unsigned int vehicle) {
    return std::unique_ptr<Component>(new T(vehicle));
}

const Assembly ASSEMBLY[] = {&assemble<Sensor>, &assemble<Powertrain>, &assemble<ECU>,
                             &assemble<Actuator>, &assemble<Fusor>};
const unsigned int COMPONENTS = sizeof(ASSEMBLY) / sizeof(*ASSEMBLY);

// Speed from how far the GPS moved the vehicle since the last reading, mm/s.
class Speedometer {
 public:
    explicit Speedometer(const Position &here)
            : _last(here), _at(std::chrono::steady_clock::now()) {
    }

    std::int32_t read(const Position &here) {
        auto now = std::chrono::steady_clock::now();
        double seconds = std::chrono::duration<double>(now - _at).count();
        double metres = std::hypot(here.x() - _last.x(), here.y() - _last.y());
        _last = here;
        _at = now;
        return seconds > 0 ? static_cast<std::int32_t>(metres * 1000 / seconds) : 0;
    }

 private:
    Position _last;
    std::chrono::steady_clock::time_point _at;
};

int run_component(unsigned int vehicle, unsigned int index) {
    try {
        ASSEMBLY[index](vehicle)->run(SECONDS);
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "vm%u component %u: %s\n", vehicle, index, error.what());
        return 1;
    }
}

// The RCU produces the vehicle's speed and wants the other vehicles'. It keeps
// reading until the components are done.
int run_vehicle(unsigned int id) {
    pid_t child[COMPONENTS];
    unsigned int started = 0;
    for (; started < COMPONENTS; ++started) {
        child[started] = fork();
        if (child[started] == 0) {
            // exit(), so the stack's statics are destroyed and the bus is left.
            std::exit(run_component(id, started));
        }
        if (child[started] < 0) {
            break;
        }
    }
    int failures = started == COMPONENTS ? 0 : 1;

    // After the fork: the raw socket and its threads belong to this process only.
    std::unique_ptr<Agent> rcu;
    try {
        rcu.reset(new Agent(protocol(), local(Protocol<>::PORT_RCU)));
    } catch (const std::exception &error) {
        std::fprintf(stderr, "vm%u: %s\n", id, error.what());
        ++failures;
    }

    std::uint32_t heard = 0;
    unsigned int foreign = 0;
    std::thread listener;
    std::unique_ptr<Speedometer> speedometer;
    if (rcu) {
        Agent *agent = rcu.get();
        Speedometer *meter = new Speedometer(agent->position());
        speedometer.reset(meter);
        agent->produce(TEDS::VELOCITY, [agent, meter] { return meter->read(agent->position()); });
        agent->subscribe(TEDS::VELOCITY, VELOCITY_PERIOD_US);
        listener = std::thread([agent, &heard, &foreign] {
            Agent::Reading reading;
            while (agent->receive(&reading)) {
                if (reading.message.origin().position.quadrant() != agent->position().quadrant()) {
                    ++foreign;
                }
                if (vehicle_of(reading.message) < 32) {
                    heard |= 1u << vehicle_of(reading.message);
                }
            }
        });
    }

    for (unsigned int index = 0; index < started; ++index) {
        int status = 0;
        waitpid(child[index], &status, 0);
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            ++failures;
        }
    }

    if (rcu) {
        rcu->stop();
        listener.join();
        unsigned int peers = 0;
        for (std::uint32_t bits = heard; bits != 0; bits &= bits - 1) {
            ++peers;
        }
        std::printf("VEHICLE vm=%u quad=%d peers=%u foreign=%u who=%s\n", id,
                    rcu->position().quadrant(), peers, foreign, list_of(heard).c_str());
    }
    return failures == 0 ? 0 : 1;
}

// Wants the speed of the vehicles in its quadrant; runs until the test stops it.
int run_rsu() {
    Agent rsu(protocol(), local(Protocol<>::PORT_RSU));
    short quadrant = rsu.position().quadrant();
    std::printf("RSU ready quad=%d\n", quadrant);
    rsu.subscribe(TEDS::VELOCITY, VELOCITY_PERIOD_US);
    std::uint32_t heard = 0;
    Agent::Reading reading;
    while (rsu.receive(&reading)) {
        unsigned int vehicle = vehicle_of(reading.message);
        if (vehicle < 32 && (heard & (1u << vehicle)) == 0) {
            heard |= 1u << vehicle;
            std::printf("RSU HEARD quad=%d vehicle=%u\n", quadrant, vehicle);
        }
    }
    return 0;
}

// There for its clock only.
int run_central() {
    Communicator<Protocol<>> central(protocol(), local(Protocol<>::PORT_CENTRAL));
    std::printf("RSU ready central\n");
    Message message;
    while (central.receive(&message)) {
    }
    return 0;
}

bool booted_in_vm() {
    char text[1024] = {};
    std::FILE *cmdline = std::fopen("/proc/cmdline", "r");
    if (cmdline == nullptr) {
        return false;
    }
    std::size_t length = std::fread(text, 1, sizeof(text) - 1, cmdline);
    std::fclose(cmdline);
    text[length] = '\0';
    return std::strstr(text, "so2.vm_id=") != nullptr;
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);

    const char *text = std::getenv("SO2_VM_ID");
    unsigned int id = text == nullptr ? 0 : static_cast<unsigned int>(std::atoi(text));
    if (id == 0) {
        std::fprintf(stderr, "SO2_VM_ID is not set; /init exports it from so2.vm_id\n");
        return 1;
    }

    int result = 0;
    try {
        if (id == CENTRAL_ID) {
            return run_central();
        }
        if (id >= RSU_FIRST_ID && id < RSU_FIRST_ID + RSU_COUNT) {
            return run_rsu();
        }
        result = run_vehicle(id);
    } catch (const std::exception &error) {
        std::fprintf(stderr, "vm%u: %s\n", id, error.what());
        return 1;
    }

    // The fleet test waits for the VM to power off; never power off anything else.
    std::printf("VEHICLE %u finished with status %d, powering off\n", id, result);
    if (booted_in_vm()) {
        reboot(RB_POWER_OFF);
    }
    return result;
}
