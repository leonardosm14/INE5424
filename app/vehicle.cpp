/**
 * vehicle.cpp
 * INE5424
 *
 * Vehicle entry point for P1 (stage 1)
 *
 * Copyright (c) 2026. All rights reserved.
 */

#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <unordered_map>

#include "lib/include/engine.h"
#include "lib/include/nic.h"
#include "lib/include/utils/defs.h"
#include "lib/include/utils/statistics.h"

namespace {

constexpr useconds_t kPingIntervalUs = 5000000;

struct Message {
    unsigned int vehicle_id;
    unsigned int seq;
    long send_time_ns;
    bool pong;
};

long now_ns() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<long>(ts.tv_sec) * 1000000000L + ts.tv_nsec;
}

// Reply-only components have nothing to do on their main thread: replies
// and RTT recording both happen on Engine's notify thread. pause() blocks
// without spinning until a signal arrives (e.g. on process teardown).
void pause_forever() {
    while (true) {
        pause();
    }
}

// NIC's constructor is protected (per spec); a concrete subclass is needed
// to instantiate one directly, as done here in place of a Protocol layer.
class Component_NIC : public NIC<Engine> {};

// Replies to pings from other vehicles and reports RTT for our own pongs.
class Message_Observer : public NIC<Engine>::Observer {
 public:
    Message_Observer(const char *role, Component_NIC *nic, unsigned int vehicle_id)
            : _role(role), _nic(nic), _vehicle_id(vehicle_id) {
    }

    void update(NIC<Engine>::Observed *observed, Ethernet::Protocol c,
                Buffer<Ethernet::Frame> *buf) override {
        (void)observed;
        (void)c;
        Message msg;
        std::memcpy(&msg, buf->frame()->payload, sizeof(msg));
        const Ethernet::Address &src = buf->frame()->src;

        if (!msg.pong) {
            Message reply = msg;
            reply.pong = true;
            _nic->send(src, VEHICLE_PROTOCOL, &reply, sizeof(reply));
        } else if (msg.vehicle_id == _vehicle_id) {
            double rtt_ms = static_cast<double>(now_ns() - msg.send_time_ns) / 1e6;
            // seq 0 is this component's very first ping; the peer may still be
            // settling right after its own boot, so it isn't representative.
            if (msg.seq > 0) {
                const unsigned int last_seq = _last_seen_seq[msg.vehicle_id];
                if (msg.seq <= last_seq) {
                    _nic->free(buf);
                    return;
                }
                _last_seen_seq[msg.vehicle_id] = msg.seq;

                _stats.record(rtt_ms);
                if (_stats.count % kSummaryEvery == 0) {
                    std::printf(
                            "[%s] latency: avg %.3f ms | min %.3f ms | max %.3f ms | %u samples\n",
                            _role, _stats.average_ms(), _stats.min_ms, _stats.max_ms, _stats.count);
                }
            }
        }
        _nic->free(buf);
    }

 private:
    // Each broadcast can draw a reply from every sibling process (3 per
    // vehicle) on every other booted vehicle, so this still fires every
    // few ping cycles rather than only once every 25 s.
    static constexpr unsigned int kSummaryEvery = 25;
    const char *_role;
    Component_NIC *_nic;
    unsigned int _vehicle_id;
    Rtt_Stats _stats;
    std::unordered_map<unsigned int, unsigned int> _last_seen_seq;
};

// One component = one process = one NIC instance, matching the reference
// repo's single-role-per-VM design instead of spawning three component
// processes inside every VM and creating a broadcast storm.
const char *role_for_vehicle(unsigned int vehicle_id) {
    switch (vehicle_id) {
        case 1:
            return "sensor";
        case 2:
            return "powertrain";
        case 3:
            return "ecu";
        default:
            return "idle";
    }
}

void run_component(const char *role) {
    Component_NIC nic;

    // Identity is the NIC's own MAC (read straight from the interface, not
    // an environment variable), so it works on any setup. The last octet is
    // used as a compact numeric id, unique per interface.
    unsigned int vehicle_id = nic.address().bytes()[5];

    Message_Observer observer(role, &nic, vehicle_id);
    nic.attach(&observer, VEHICLE_PROTOCOL);

    // Only the configured active sender emits pings. The other VM roles just
    // listen and reply, matching the reference repo's role distribution.
    if (std::strcmp(role, "sensor") != 0 && std::strcmp(role, "powertrain") != 0 &&
        std::strcmp(role, "ecu") != 0) {
        pause_forever();
        return;
    }

    // Reply-only roles are still attached observers and will answer incoming
    // pings without transmitting their own traffic, keeping the fleet traffic
    // pattern close to the reference repo.
    if (std::strcmp(role, "sensor") != 0) {
        pause_forever();
        return;
    }

    // Pings repeat forever instead of firing once at startup: VMs don't
    // boot in lockstep, so a one-shot broadcast can miss peers that are
    // still booting. Replies (pongs) run on Engine's own notify thread,
    // concurrently with this loop.
    for (unsigned int seq = 0;; ++seq) {
        Message ping{vehicle_id, seq, now_ns(), false};
        nic.send(Ethernet::Address::BROADCAST, VEHICLE_PROTOCOL, &ping, sizeof(ping));
        usleep(kPingIntervalUs);
    }
}

}  // namespace

int main(int argc, char *argv[]) {
    (void)argc;
    (void)argv;

    // Components loop forever and get killed externally (never exit
    // cleanly), so force line buffering: otherwise printf output can sit in
    // stdio's buffer and be lost when the VM is torn down mid-run.
    std::setvbuf(stdout, nullptr, _IOLBF, 0);

    Component_NIC nic;
    unsigned int vehicle_id = nic.address().bytes()[5];
    const char *role = role_for_vehicle(vehicle_id);
    run_component(role);
    _exit(0);
}
