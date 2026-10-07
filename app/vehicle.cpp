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

#include <arpa/inet.h>
#include <time.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <memory>
#include <thread>

namespace {

// How many readings each component publishes before reporting and leaving.
// Five components on five vehicles gives a few hundred request/response pairs,
// enough to throw away the warm-up and still have something to measure.
constexpr unsigned int MESSAGES = 20;

typedef std::unique_ptr<Component> (*Assembly)(unsigned int);

template <typename T>
std::unique_ptr<Component> assemble(unsigned int vehicle) {
    return std::unique_ptr<Component>(new T(vehicle));
}

// One entry per process: which kind of Component each child turns into.
const Assembly ASSEMBLY[] = {&assemble<Sensor>, &assemble<Powertrain>, &assemble<ECU>,
                             &assemble<Actuator>, &assemble<Fusor>};

constexpr unsigned int COMPONENTS = sizeof(ASSEMBLY) / sizeof(*ASSEMBLY);

// The machine the fleet test boots as the RSU: the last id the starter's
// launcher accepts, so it never collides with a vehicle.
constexpr unsigned int RSU_ID = 254;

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
    std::unique_ptr<Endpoint> rcu;
    if (complete) {
        try {
            rcu.reset(new Endpoint(channel(), local(PORT_RCU)));
        } catch (const std::exception &error) {
            // The components then wait for a clock that never comes, and the
            // fleet's timeout ends the run; this line says why.
            std::fprintf(stderr, "vm%u: %s\n", _id, error.what());
            complete = false;
        }
    }

    // The RCU hears everything broadcast, so it reads until the very end:
    // a queue nobody drains would keep the buffers the bridging needs.
    std::uint32_t heard = 0;
    std::thread listener;
    if (rcu) {
        Endpoint *endpoint = rcu.get();
        listener = std::thread([endpoint, &heard] {
            Message message;
            while (endpoint->receive(&message)) {
                if (message.size() < sizeof(Payload)) {
                    continue;
                }
                Payload data;
                std::memcpy(&data, message.data(), sizeof(data));
                if (data.kind == KIND_HELLO && data.vehicle < 32) {
                    heard |= 1u << data.vehicle;
                }
            }
        });
        announce(endpoint);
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
        rcu.reset();
        unsigned int peers = 0;
        for (unsigned int bit = 0; bit < 32; ++bit) {
            peers += (heard >> bit) & 1u;
        }
        std::printf("VEHICLE vm=%u peers=%u\n", _id, peers);
    }

    return failures == 0 ? 0 : 1;
}

// Over the same API the components use: same Endpoint, same Message, to
// everyone. Like any other agent, it names no layer below its own end-point.
void Vehicle::announce(Endpoint *endpoint) {
    timespec deadline;
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    for (unsigned int seq = 0; seq < _messages; ++seq) {
        Payload hello = {};
        hello.kind = KIND_HELLO;
        hello.vehicle = static_cast<std::uint8_t>(_id);
        hello.port = htons(PORT_RCU);
        hello.seq = htonl(seq);

        Message message(&hello, sizeof(hello));
        endpoint->send(&message);

        advance(&deadline, PERIOD_NS);
        wait_until(deadline);
    }
}

int Vehicle::run_component(unsigned int index) {
    try {
        std::unique_ptr<Component> component = ASSEMBLY[index](_id);
        component->run(_messages);
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "vm%u component %u: %s\n", _id, index, error.what());
        return 1;
    }
}

namespace {

// The roadside unit: a fixed point by the road, and the machine every vehicle
// takes its time from. It runs until the fleet test stops its machine.
int run_rsu() {
    try {
        Endpoint rsu(channel(), local(PORT_RSU));
        std::printf("RSU ready\n");
        Message message;
        while (rsu.receive(&message)) {
        }
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "rsu: %s\n", error.what());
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
    if (static_cast<unsigned int>(std::atoi(id)) == RSU_ID) {
        return run_rsu();
    }

    Vehicle vehicle(static_cast<unsigned int>(std::atoi(id)), MESSAGES);
    int result = vehicle.run();

    if (booted_as_vehicle()) {
        std::printf("VEHICLE %s finished with status %d, powering off\n", id, result);
        reboot(RB_POWER_OFF);
    }
    return result;
}
