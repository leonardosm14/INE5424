/**
 * vehicle.cpp
 * INE5424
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
#include <string>
#include <thread>

#include "app/component.h"
#include "app/trace.h"

namespace {

// How long each component runs once its clock is synchronised.
const unsigned int SECONDS = 20;
const std::uint32_t VELOCITY_PERIOD_US = 1000000;

const unsigned int RSU_FIRST_ID = 250;
const unsigned int RSU_COUNT = 4;
const unsigned int CENTRAL_ID = 254;

const unsigned int COMPONENTS = 5;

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

void run_component(unsigned int vehicle, unsigned int index) {
    switch (index) {
        case 0:
            Sensor(vehicle).run(SECONDS);
            break;
        case 1:
            Powertrain(vehicle).run(SECONDS);
            break;
        case 2:
            ECU(vehicle).run(SECONDS);
            break;
        case 3:
            Actuator(vehicle).run(SECONDS);
            break;
        case 4:
            Fusor(vehicle).run(SECONDS);
            break;
    }
}

int component_process(unsigned int vehicle, unsigned int index) {
    try {
        init(Station::COMPONENT);
        run_component(vehicle, index);
        finish();
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "vm%u component %u: %s\n", vehicle, index, error.what());
        return 1;
    }
}

bool on_cmdline(const char *option) {
    char text[1024] = {};
    std::FILE *cmdline = std::fopen("/proc/cmdline", "r");
    if (cmdline == nullptr) {
        return false;
    }
    std::size_t length = std::fread(text, 1, sizeof(text) - 1, cmdline);
    std::fclose(cmdline);
    text[length] = '\0';
    return std::strstr(text, option) != nullptr;
}

bool booted_in_vm() {
    return on_cmdline("so2.vm_id=");
}

// Vehicle N follows the dataset's vehicle N - 1, the one the image carries.
std::unique_ptr<Trace> trace_of(unsigned int id) {
    if (!on_cmdline("so2.trace=")) {
        return nullptr;
    }
    return std::make_unique<Trace>("/student/vehicle_" + std::to_string(id - 1) + ".csv");
}

// The RCU produces the vehicle's speed and wants the other vehicles'. It keeps
// reading until the components are done.
int run_vehicle(unsigned int id) {
    // Placed before the fork, so no component ever reads a position that is not the trace's.
    std::unique_ptr<Trace> trace = trace_of(id);
    std::unique_ptr<Replay> replay;
    if (trace) {
        replay = std::make_unique<Replay>(id, *trace);
        std::printf("TRACE vm=%u rows=%zu start_quad=%d\n", id, trace->size(),
                    trace->at(0).quadrant());
    }

    pid_t child[COMPONENTS];
    unsigned int started = 0;
    for (; started < COMPONENTS; ++started) {
        child[started] = fork();
        if (child[started] == 0) {
            std::exit(component_process(id, started));
        }
        if (child[started] < 0) {
            break;
        }
    }
    int failures = started == COMPONENTS ? 0 : 1;

    // After the fork: the raw socket and its threads belong to this process only.
    init(Station::GATEWAY);
    if (replay) {
        replay->start();
    }
    {  // the RCU's agent goes before finish()
        Speedometer speedometer(Agent::position());
        Agent rcu(protocol(), local(ROLE_RCU));
        rcu.produce(TEDS::VELOCITY, [&speedometer] { return speedometer.read(Agent::position()); });
        rcu.subscribe(TEDS::VELOCITY, VELOCITY_PERIOD_US);

        std::uint32_t heard = 0;
        unsigned int foreign = 0;
        const bool traced = replay != nullptr;
        std::thread listener([&rcu, &heard, &foreign, traced, id] {
            Agent::Reading reading;
            while (rcu.receive(&reading)) {
                // What the library stamped on a neighbour's message: its time and place.
                if (traced) {
                    const Message::Origin &from = reading.message.origin();
                    std::printf("RX vm=%u from=%u t_ns=%lld x=%d y=%d\n", id,
                                vehicle_of(reading.message), reading.message.timestamp(),
                                from.position.x(), from.position.y());
                }
                if (reading.message.origin().position.quadrant() != rcu.position().quadrant()) {
                    ++foreign;
                }
                if (vehicle_of(reading.message) < 32) {
                    heard |= 1u << vehicle_of(reading.message);
                }
            }
        });

        for (unsigned int index = 0; index < started; ++index) {
            int status = 0;
            waitpid(child[index], &status, 0);
            if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
                ++failures;
            }
        }

        rcu.stop();
        listener.join();
        if (replay) {
            replay->stop();
            std::printf("TRACE vm=%u crossings=%u\n", id, replay->crossings());
        }
        unsigned int peers = 0;
        for (unsigned int vehicle = 0; vehicle < 32; ++vehicle) {
            if (heard & (1u << vehicle)) {
                ++peers;
            }
        }
        std::printf("VEHICLE vm=%u quad=%d peers=%u foreign=%u rejected=%u who=%s\n", id,
                    rcu.position().quadrant(), peers, foreign, Protocol<>::rejected(),
                    list_of(heard).c_str());
    }
    finish();
    return failures == 0 ? 0 : 1;
}

// Wants the speed of the vehicles in its quadrant; runs until the test stops it.
int run_rsu() {
    init(Station::RSU);
    Agent rsu(protocol(), local(ROLE_RSU));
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

// There for its clock only: its PTP answers on the receive thread.
int run_central() {
    init(Station::CENTRAL);
    std::printf("RSU ready central\n");
    for (;;) {
        pause();
    }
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
