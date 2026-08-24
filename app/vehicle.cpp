/**
 * vehicle.cpp
 * INE5424 - P1 (Stage 1)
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

// Readings published by each component before it reports and leaves. With five
// components on each of five vehicles this yields a few hundred paired
// request/response samples, enough to discard the warm-up and still measure.
constexpr unsigned int MESSAGES = 20;

typedef std::unique_ptr<Component> (*Assembly)(unsigned int);

template <typename T>
std::unique_ptr<Component> assemble(unsigned int vehicle) {
    return std::unique_ptr<Component>(new T(vehicle));
}

// One entry, one process: which specialisation of Component each child becomes.
const Assembly ASSEMBLY[] = {&assemble<Sensor>, &assemble<Powertrain>, &assemble<ECU>,
                             &assemble<Actuator>, &assemble<Fusor>};

constexpr unsigned int COMPONENTS = sizeof(ASSEMBLY) / sizeof(*ASSEMBLY);

// The vehicle is the virtual machine, so when it is done the machine stops -
// that is what lets the fleet test wait on the QEMU processes themselves instead
// of watching their console output. Guarded by the boot parameter our own
// launcher passes, so running this binary anywhere else can never power a
// machine off.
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
            // exit() and not _exit(): the stack of this component is built on
            // function-local statics, and only exit() destroys them - stopping
            // the receive thread and closing the socket. Nothing is buffered at
            // this point, so flushing an inherited buffer cannot duplicate output.
            std::exit(run_component(index));
        }
        if (child[index] < 0) {
            std::fprintf(stderr, "vm%u: failed to fork component %u\n", _id, index);
            complete = false;
            break;
        }
        ++started;
    }

    // Only now, and never before the fork: this process's socket, the owner the
    // kernel records for its SIGIO and the flag saying its receive thread is up
    // would all be inherited by every child, and no child would start a receive
    // thread of its own.
    unsigned int peers = 0;
    if (complete) {
        try {
            peers = announce();
        } catch (const std::exception &error) {
            // The same treatment the children get. Without it a socket that
            // cannot be opened aborts this process, the children already forked
            // are never waited for, and the machine never powers itself off:
            // the fleet would sit there until the timeout kills it, blaming the
            // wrong thing.
            std::fprintf(stderr, "vm%u: %s\n", _id, error.what());
            complete = false;
        }
    }

    // The components already created are waited for even when the fork of a
    // later one failed: leaving them running would outlive the vehicle.
    int failures = complete ? 0 : 1;
    for (unsigned int index = 0; index < started; ++index) {
        int status = 0;
        waitpid(child[index], &status, 0);
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            ++failures;
        }
    }

    std::printf("VEHICLE vm=%u port=%u peers=%u\n", _id, PORT_VEHICLE, peers);
    return failures == 0 ? 0 : 1;
}

// Publishes this vehicle's presence and listens for the other vehicles doing the
// same, on the very API the components use: the same Endpoint, the same
// Message, the same broadcast. Like every other agent, it names no layer below
// its own end-point.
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
    listener.join();  // nothing else touches `heard`, and this is where it settles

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
