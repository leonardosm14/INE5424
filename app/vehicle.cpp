/**
 * vehicle.cpp
 * INE5424 - P1 (Stage 1)
 *
 * Raw Ethernet broadcast communication for autonomous vehicle systems.
 * Each VM = one vehicle; one process per VM (multi-process comes in P2).
 * Only "sensor" role sends periodic broadcast pings.
 * All roles reply to pings with unicast pongs.
 * RTT measured in microseconds using sender's monotonic clock.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <stdexcept>

#include "lib/include/engine.h"
#include "lib/include/nic.h"
#include "lib/include/utils/defs.h"
#include "lib/include/utils/statistics.h"

namespace {

// P1: 5-second interval to avoid network congestion
constexpr useconds_t kPingIntervalUs = 5000000;

// P1: Simple message struct (byte array in Ethernet payload)
struct Message {
    unsigned int vehicle_id;          // Sender's identity (MAC last octet)
    unsigned int seq;                 // Sequence number
    unsigned long long send_time_ns;  // Nanosecond timestamp (CLOCK_MONOTONIC)
    bool is_pong;                     // false=ping (broadcast), true=pong (unicast)
} __attribute__((packed));

// Pause forever (for non-sender roles waiting for async notifications)
void pause_forever() {
    while (true) {
        pause();
    }
}

// NIC subclass (constructor is protected per API spec)
class Component_NIC : public NIC<Engine> {};

// Observer for async frame reception (runs on Engine's SIGIO notification thread)
class Message_Observer : public NIC<Engine>::Observer {
 public:
    Message_Observer(const char *role, Component_NIC *nic, unsigned int vehicle_id)
            : _role(role), _nic(nic), _vehicle_id(vehicle_id) {
    }

    void update(NIC<Engine>::Observed *observed, Ethernet::Protocol prot,
                Buffer<Ethernet::Frame> *buf) override {
        (void)observed;
        (void)prot;

        Message msg;
        std::memcpy(&msg, buf->frame()->payload, sizeof(msg));
        const Ethernet::Address &src_mac = buf->frame()->src;

        // P1: Reply to any incoming ping with a unicast pong
        if (!msg.is_pong) {
            Message pong = msg;
            pong.is_pong = true;
            _nic->send(src_mac, VEHICLE_PROTOCOL, &pong, sizeof(pong));
        }
        // P1: Measure RTT for our own pongs (sender-side measurement)
        else if (msg.vehicle_id == _vehicle_id && msg.seq > 0) {
            unsigned long long rtt_ns = now_ns() - msg.send_time_ns;

            _stats.record(rtt_ns);

            // Periodic summary every 10 RTT samples
            if (_stats.count % 10 == 0) {
                std::printf(
                        "[%s] RTT stats: avg %.1f µs | min %.1f µs | max %.1f µs | %u samples\n",
                        _role, _stats.average_us(), _stats.min_us(), _stats.max_us(), _stats.count);
            }
        }

        _nic->free(buf);
    }

    const Rtt_Stats &stats() const {
        return _stats;
    }

 private:
    const char *_role;
    Component_NIC *_nic;
    unsigned int _vehicle_id;
    Rtt_Stats _stats;
};

// P1: One role per VM (no multi-process forking in stage 1)
const char *role_for_vehicle(unsigned int vehicle_id) {
    switch (vehicle_id) {
        case 1:
            return "sensor";  // Active ping sender
        case 2:
            return "powertrain";  // Passive responder
        case 3:
            return "ecu";  // Passive responder
        case 4:
            return "actuator";  // Passive responder
        case 5:
            return "fusor";  // Passive responder
        default:
            return "idle";
    }
}

void run_component(const char *role, Component_NIC *nic, Message_Observer *observer) {
    unsigned int vehicle_id = nic->address().bytes()[5];

    // Attach observer for async frame reception via Engine's SIGIO handler
    nic->attach(observer, VEHICLE_PROTOCOL);

    // P1: Only "sensor" role actively sends periodic broadcasts
    if (std::strcmp(role, "sensor") != 0) {
        std::printf("[%s] VM%u passive mode (replies only)\n", role, vehicle_id);
        pause_forever();  // Other roles just reply via observer callbacks
        return;
    }

    // Sensor role: periodic broadcast ping loop
    std::printf("[%s] VM%u active ping mode (interval %.1f s)\n", role, vehicle_id,
                kPingIntervalUs / 1e6);

    for (unsigned int seq = 0;; ++seq) {
        Message ping;
        ping.vehicle_id = vehicle_id;
        ping.seq = seq;
        ping.send_time_ns = now_ns();
        ping.is_pong = false;

        nic->send(Ethernet::Address::BROADCAST, VEHICLE_PROTOCOL, &ping, sizeof(ping));

        usleep(kPingIntervalUs);
    }
}

}  // namespace

int main(int argc, char *argv[]) {
    (void)argc;
    (void)argv;

    // P1: Force line buffering (VM can be killed abruptly, losing stdio buffer)
    std::setvbuf(stdout, nullptr, _IOLBF, 0);

    // P1: Single process per VM (no fork() in stage 1)
    Component_NIC nic;
    unsigned int vehicle_id = nic.address().bytes()[5];
    const char *role = role_for_vehicle(vehicle_id);

    std::printf("[%s] VM%u starting (MAC %02x:%02x:%02x:%02x:%02x:%02x)\n", role, vehicle_id,
                nic.address().bytes()[0], nic.address().bytes()[1], nic.address().bytes()[2],
                nic.address().bytes()[3], nic.address().bytes()[4], nic.address().bytes()[5]);

    Message_Observer observer(role, &nic, vehicle_id);
    run_component(role, &nic, &observer);

    return 0;
}
