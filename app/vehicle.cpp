/**
 * vehicle.cpp
 * INE5424
 *
 * Copyright (c) 2026. All rights reserved.
 */

#include "app/vehicle.h"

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

namespace {

// How long each component produces and listens, once its clock is synchronised.
constexpr unsigned int SECONDS = 20;

// What the RCUs and the RSUs ask each other for.
constexpr std::uint32_t RCU_PERIOD_US = 1000000;

typedef std::unique_ptr<Component> (*Assembly)(unsigned int);

template <typename T>
std::unique_ptr<Component> assemble(unsigned int vehicle) {
    return std::unique_ptr<Component>(new T(vehicle));
}

// One entry per process: which kind of Component each child turns into.
const Assembly ASSEMBLY[] = {&assemble<Sensor>, &assemble<Powertrain>, &assemble<ECU>,
                             &assemble<Actuator>, &assemble<Fusor>};

constexpr unsigned int COMPONENTS = sizeof(ASSEMBLY) / sizeof(*ASSEMBLY);

// The machines the fleet test boots as RSUs, one per quadrant: the ids from
// the starter's launcher that never collide with a vehicle. Which quadrant a
// machine is in is the GPS's to say, and an RSU is told at boot.
constexpr unsigned int RSU_FIRST_ID = 250;
constexpr unsigned int RSU_COUNT = 4;
// The central RSU, in no quadrant, which the four RSUs take their time from.
constexpr unsigned int CENTRAL_ID = 254;

// The vehicle is the machine, so when it finishes the machine goes down. That
// is what lets the fleet test wait on the QEMU processes instead of scraping
// their console. Guarded by the boot parameter our launcher passes, so running
// this binary anywhere else can never power anything off.
bool booted_as_vehicle() {
    std::FILE *cmdline = std::fopen("/proc/cmdline", "r");
    if (cmdline == nullptr) {
        return false;
    }
    char parameters[1024] = {};
    std::size_t length = std::fread(parameters, 1, sizeof(parameters) - 1, cmdline);
    std::fclose(cmdline);
    parameters[length] = '\0';
    return std::strstr(parameters, "so2.vm_id=") != nullptr;
}

// The vehicle's speed, from how far the GPS moved it since the last reading.
class Speedometer {
 public:
    void reset(const Position &here) {
        _last = here;
        _at = std::chrono::steady_clock::now();
    }

    // Millimetres per second.
    std::int32_t read(const Position &here) {
        std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
        double seconds = std::chrono::duration<double>(now - _at).count();
        double metres = std::hypot(here.x() - _last.x(), here.y() - _last.y());
        _last = here;
        _at = now;
        if (seconds <= 0) {
            return 0;
        }
        return static_cast<std::int32_t>(metres * 1000 / seconds);
    }

 private:
    Position _last;
    std::chrono::steady_clock::time_point _at;
};

}  // namespace

int Vehicle::run() {
    pid_t child[COMPONENTS];
    unsigned int started = 0;
    bool complete = true;

    for (unsigned int index = 0; index < COMPONENTS; ++index) {
        child[index] = fork();
        if (child[index] == 0) {
            // exit() rather than _exit(): this component's stack lives in
            // function-local statics and only exit() destroys them, which stops
            // the receive thread and leaves the bus. Nothing is buffered here,
            // so flushing an inherited buffer cannot duplicate output.
            std::exit(run_component(index));
        }
        if (child[index] < 0) {
            std::fprintf(stderr, "vm%u: failed to fork component %u\n", _id, index);
            complete = false;
            break;
        }
        ++started;
    }

    // Only now, never before the fork. The RCU's stack opens the raw socket,
    // and the kernel records this process as the owner of its SIGIO, and it
    // starts threads; fork() would copy the socket into every child but none of
    // the threads. The components meanwhile wait in their own end-points for
    // this one to synchronise the vehicle's clock.
    std::unique_ptr<Smart> rcu;
    if (complete) {
        try {
            rcu.reset(new Smart(channel(), local(PORT_RCU)));
        } catch (const std::exception &error) {
            // The components then wait for a clock that never comes, and the
            // fleet's timeout ends the run; this line says why.
            std::fprintf(stderr, "vm%u: %s\n", _id, error.what());
            complete = false;
        }
    }

    // The RCU produces the vehicle's speed and wants the other vehicles'. It
    // reads until the very end: a queue nobody drains would keep the buffers
    // the bridging needs, and reading is also how it takes in interests.
    std::uint32_t heard = 0;
    unsigned int foreign = 0;
    std::thread listener;
    Speedometer speedometer;
    if (rcu) {
        Smart *agent = rcu.get();
        speedometer.reset(agent->position());
        agent->produce(TEDS::VELOCITY, [agent, &speedometer] {
            return speedometer.read(agent->position());
        });
        agent->subscribe(TEDS::VELOCITY, RCU_PERIOD_US);
        listener = std::thread([agent, &heard, &foreign] {
            Smart::Reading reading;
            while (agent->receive(&reading)) {
                if (reading.message.origin().position.quadrant() !=
                    agent->position().quadrant()) {
                    ++foreign;
                }
                unsigned int vehicle = vehicle_of(reading.message);
                if (vehicle < 32) {
                    heard |= 1u << vehicle;
                }
            }
        });
    }

    // Wait for the components already started even if a later step failed,
    // otherwise they outlive the vehicle.
    int failures = complete ? 0 : 1;
    for (unsigned int index = 0; index < started; ++index) {
        int status = 0;
        waitpid(child[index], &status, 0);
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            ++failures;
        }
    }

    if (rcu) {
        rcu->stop();
        listener.join();  // nothing else touches `heard`, so it is final after this
        short quadrant = rcu->position().quadrant();
        rcu.reset();
        char who[128];
        unsigned int length = 0;
        unsigned int peers = 0;
        for (unsigned int bit = 0; bit < 32; ++bit) {
            if ((heard & (1u << bit)) == 0) {
                continue;
            }
            ++peers;
            int written = std::snprintf(who + length, sizeof(who) - length, "%s%u",
                                        length == 0 ? "" : ",", bit);
            if (written > 0 && static_cast<unsigned int>(written) < sizeof(who) - length) {
                length += static_cast<unsigned int>(written);
            }
        }
        who[length] = '\0';
        std::printf("VEHICLE vm=%u quad=%d peers=%u foreign=%u who=%s\n", _id, quadrant, peers,
                    foreign, who);
    }

    return failures == 0 ? 0 : 1;
}

int Vehicle::run_component(unsigned int index) {
    try {
        std::unique_ptr<Component> component = ASSEMBLY[index](_id);
        component->run(_seconds);
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "vm%u component %u: %s\n", _id, index, error.what());
        return 1;
    }
}

namespace {

// The roadside unit: fixed in one quadrant, and the machine every vehicle in it
// takes its time from. It wants the speed of the vehicles around it, runs until
// the fleet test stops its machine, and says which vehicle it hears the first
// time it hears it, so the log is complete whenever it is cut.
int run_rsu() {
    try {
        Smart rsu(channel(), local(PORT_RSU));
        std::printf("RSU ready quad=%d\n", rsu.position().quadrant());
        rsu.subscribe(TEDS::VELOCITY, RCU_PERIOD_US);
        std::uint32_t heard = 0;
        Smart::Reading reading;
        while (rsu.receive(&reading)) {
            unsigned int vehicle = vehicle_of(reading.message);
            if (vehicle < 32 && (heard & (1u << vehicle)) == 0) {
                heard |= 1u << vehicle;
                std::printf("RSU HEARD quad=%d vehicle=%u\n", rsu.position().quadrant(), vehicle);
            }
        }
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "rsu: %s\n", error.what());
        return 1;
    }
}

// The central RSU hears only what is stamped for no quadrant, which is nothing
// an application sends. It is there for its clock.
int run_central() {
    try {
        Endpoint central(channel(), local(PORT_CENTRAL));
        std::printf("RSU ready central\n");
        Message message;
        while (central.receive(&message)) {
        }
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "central rsu: %s\n", error.what());
        return 1;
    }
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);

    const char *id = std::getenv("SO2_VM_ID");
    if (id == nullptr || std::atoi(id) <= 0) {
        std::fprintf(stderr, "SO2_VM_ID is not set; /init exports it from so2.vm_id\n");
        return 1;
    }
    unsigned int machine = static_cast<unsigned int>(std::atoi(id));
    if (machine == CENTRAL_ID) {
        return run_central();
    }
    if (machine >= RSU_FIRST_ID && machine < RSU_FIRST_ID + RSU_COUNT) {
        return run_rsu();
    }

    Vehicle vehicle(static_cast<unsigned int>(std::atoi(id)), SECONDS);
    int result = vehicle.run();

    if (booted_as_vehicle()) {
        std::printf("VEHICLE %s finished with status %d, powering off\n", id, result);
        reboot(RB_POWER_OFF);
    }
    return result;
}
