/**
 * vehicle.cpp
 * INE5424
 *
 * Vehicle entry point for P1 (stage 1): forks one POSIX process per vehicle
 * component (see COMPONENTS in defs.h), each broadcasting a periodic message
 * over its own NIC and printing any frame received from other vehicles.
 * Components of the same vehicle share a MAC (same physical interface), so
 * they never see each other's frames here.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <thread>

#include "lib/include/engine.h"
#include "lib/include/nic.h"
#include "lib/include/utils/defs.h"

namespace {

// Prints frames received by one specific local component, tagged with its
// role, since every component's NIC gets its own copy of every broadcast.
class Message_Observer : public NIC<Engine>::Observer {
 public:
    explicit Message_Observer(const char *role) : _role(role) {
    }

    void update(NIC<Engine>::Observed *observed, Ethernet::Protocol c,
                Buffer<Ethernet::Frame> *buf) override {
        (void)observed;
        (void)c;
        const Ethernet::Address &src = buf->frame()->src;
        unsigned int payload_size = buf->size() - sizeof(Ethernet::Header);
        std::printf("[%s] received %u bytes from %02x:%02x:%02x:%02x:%02x:%02x: %.*s\n", _role,
                    payload_size, src.bytes()[0], src.bytes()[1], src.bytes()[2], src.bytes()[3],
                    src.bytes()[4], src.bytes()[5], static_cast<int>(payload_size),
                    buf->frame()->payload);
        delete buf;
    }

 private:
    const char *_role;
};

// One component = one process = one NIC instance, per NIC's own assumption.
void run_component(const char *role) {
    NIC<Engine> nic;
    Message_Observer observer(role);
    nic.attach(&observer, VEHICLE_PROTOCOL);

    // Identity is the NIC's own MAC (read straight from the interface, not
    // an environment variable), so it works on any setup. The last octet is
    // used as a compact numeric id, unique per interface.
    unsigned int vehicle_id = nic.address().bytes()[5];

    unsigned int counter = 0;
    while (true) {
        char message[64];
        int len = std::snprintf(message, sizeof(message), "%s %u #%u", role, vehicle_id, counter++);
        nic.send(Ethernet::Address::BROADCAST, VEHICLE_PROTOCOL, message, len);
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
}

}  // namespace

int main(int argc, char *argv[]) {
    (void)argc;
    (void)argv;

    for (const char *role : COMPONENTS) {
        pid_t pid = fork();
        if (pid < 0) {
            throw std::runtime_error("Failed to fork component process.");
        }
        if (pid == 0) {
            run_component(role);
            _exit(0);
        }
    }

    while (wait(nullptr) > 0) {
    }

    return 0;
}
