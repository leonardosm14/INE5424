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
    // One child per component, plus one for the vehicle's own announcement: the
    // gateway process keeps no end-points, so the vehicle talks as an agent of
    // its own like the components do.
    pid_t child[COMPONENTS + 1];
    unsigned int started = 0;
    bool complete = true;

    for (unsigned int index = 0; index <= COMPONENTS; ++index) {
        child[index] = fork();
        if (child[index] == 0) {
            // exit() rather than _exit(): this component's stack lives in
            // function-local statics and only exit() destroys them, which stops
            // the receive thread and leaves the bus. Nothing is buffered here,
            // so flushing an inherited buffer cannot duplicate output.
            std::exit(index < COMPONENTS ? run_component(index) : run_announce());
        }
        if (child[index] < 0) {
            std::fprintf(stderr, "vm%u: failed to fork component %u\n", _id, index);
            complete = false;
            break;
        }
        ++started;
    }

    // Only now, never before the fork. The gateway's socket and the SIGIO owner
    // the kernel records for it, the gateway's thread, this process's stack and
    // the flag saying its receive thread is up would all be copied into every
    // child, and fork() copies no thread. The gateway is how the components
    // reach the other vehicles, so it lives until they have all been waited for.
    std::unique_ptr<Gateway> gateway;
    if (complete) {
        try {
            gateway.reset(new Gateway(_id));
        } catch (const std::exception &error) {
            // Same treatment the children get. Without it, a socket that fails
            // to open aborts this process, the children already forked are never
            // waited for, and the machine never powers off. The fleet would then
            // hang until the timeout kills it, blaming the wrong thing.
            std::fprintf(stderr, "vm%u: %s\n", _id, error.what());
            complete = false;
        }
    }

    // Wait for the components already started even if a later fork failed,
    // otherwise they outlive the vehicle.
    int failures = complete ? 0 : 1;
    for (unsigned int index = 0; index < started; ++index) {
        int status = 0;
        waitpid(child[index], &status, 0);
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            ++failures;
        }
    }

    return failures == 0 ? 0 : 1;
}

int Vehicle::run_announce() {
    try {
        unsigned int peers = announce();
        std::printf("VEHICLE vm=%u port=%u peers=%u\n", _id, PORT_VEHICLE, peers);
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "vm%u announce: %s\n", _id, error.what());
        return 1;
    }
}

// Announces this vehicle and listens for the others doing the same, over the
// same API the components use: same Endpoint, same Message, same broadcast.
// Like any other agent, it names no layer below its own end-point.
unsigned int Vehicle::announce() {
    Endpoint endpoint(channel(), local(PORT_VEHICLE));

    std::uint32_t heard = 0;
    std::thread listener([&endpoint, &heard] {
        Message message;
        while (endpoint.receive(&message)) {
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

    timespec deadline;
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    for (unsigned int seq = 0; seq < _messages; ++seq) {
        Payload hello = {};
        hello.kind = KIND_HELLO;
        hello.vehicle = static_cast<std::uint8_t>(_id);
        hello.origin = static_cast<std::uint8_t>(_id);
        hello.port = htons(PORT_VEHICLE);
        hello.seq = htonl(seq);

        Message message(&hello, sizeof(hello));
        endpoint.send(&message);

        advance(&deadline, PERIOD_NS);
        wait_until(deadline);
    }

    endpoint.stop();
    listener.join();  // nothing else touches `heard`, so it is final after this

    unsigned int count = 0;
    for (unsigned int bit = 0; bit < 32; ++bit) {
        count += (heard >> bit) & 1u;
    }
    return count;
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

int main() {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);

    const char *id = std::getenv("SO2_VM_ID");
    if (id == nullptr || std::atoi(id) <= 0) {
        std::fprintf(stderr, "SO2_VM_ID is not set; /init exports it from so2.vm_id\n");
        return 1;
    }

    Vehicle vehicle(static_cast<unsigned int>(std::atoi(id)), MESSAGES);
    int result = vehicle.run();

    if (booted_as_vehicle()) {
        std::printf("VEHICLE %s finished with status %d, powering off\n", id, result);
        reboot(RB_POWER_OFF);
    }
    return result;
}
