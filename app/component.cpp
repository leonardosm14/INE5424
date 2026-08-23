/**
 * component.cpp
 * INE5424 - P1 (Stage 1)
 *
 * Copyright (c) 2026. All rights reserved.
 */

#include "app/component.h"

#include <arpa/inet.h>
#include <time.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <thread>

namespace {

constexpr long PERIOD_NS = 1000 * 1000 * 1000;

void wait_until(const timespec &deadline) {
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &deadline, nullptr) == EINTR) {
    }
}

std::int32_t to_network(std::int32_t value) {
    return static_cast<std::int32_t>(htonl(static_cast<std::uint32_t>(value)));
}

}  // namespace

Component::Component(const char *role, Role port, unsigned int vehicle)
        : _role(role),
          _port(port),
          _vehicle(vehicle),
          _random(vehicle * 16 + port),
          _endpoint(channel(), local(port)),
          _sent(0),
          _received(0),
          _peers(0),
          _readings{} {
}

void Component::run(unsigned int messages) {
    std::printf("READY vm=%u port=%u role=%s\n", _vehicle, _port, _role);

    std::thread publisher(&Component::publish, this, messages);
    serve();
    publisher.join();

    report();
}

// Five components share one serial console, so each report goes out as a single
// line in a single write instead of being assembled by successive printfs.
void Component::report() const {
    char peers[128];
    unsigned int length = 0;
    for (unsigned int peer = 0; peer < 32; ++peer) {
        if ((_peers & (1u << peer)) == 0) {
            continue;
        }
        // snprintf reports the length the output would have had, not the length
        // that fit, so a truncated write has to end the loop instead of moving
        // the cursor past the end of the array.
        int written = std::snprintf(peers + length, sizeof(peers) - length, "%s%u",
                                    length == 0 ? "" : ",", peer);
        if (written < 0 || static_cast<unsigned int>(written) >= sizeof(peers) - length) {
            break;
        }
        length += static_cast<unsigned int>(written);
    }
    peers[length] = '\0';

    unsigned int sources = 0;
    unsigned int scarcest = 0;
    for (unsigned int vehicle = 0; vehicle < MAX_VEHICLES; ++vehicle) {
        for (unsigned int role = 0; role < MAX_ROLES; ++role) {
            unsigned int readings = _readings[vehicle][role];
            if (readings != 0) {
                ++sources;
                if (scarcest == 0 || readings < scarcest) {
                    scarcest = readings;
                }
            }
        }
    }

    std::printf("RESULT vm=%u port=%u role=%s sent=%u received=%u sources=%u scarcest=%u peers=%s\n",
                _vehicle, _port, _role, _sent, _received, sources, scarcest, peers);
}

// An absolute deadline is immune to being interrupted by a signal - and SIGIO
// arrives on every frame - and does not drift, unlike sleeping for an interval.
void Component::publish(unsigned int messages) {
    timespec deadline;
    clock_gettime(CLOCK_MONOTONIC, &deadline);

    for (unsigned int seq = 0; seq < messages; ++seq) {
        Payload data = {};
        data.kind = KIND_DATA;
        data.vehicle = static_cast<std::uint8_t>(_vehicle);
        data.port = htons(_port);
        data.seq = htonl(seq);
        data.value = to_network(produce());

        if (send(data)) {
            ++_sent;
        }

        deadline.tv_nsec += PERIOD_NS;
        while (deadline.tv_nsec >= 1000 * 1000 * 1000) {
            deadline.tv_nsec -= 1000 * 1000 * 1000;
            ++deadline.tv_sec;
        }
        wait_until(deadline);
    }

    std::printf("DONE vm=%u port=%u sent=%u\n", _vehicle, _port, _sent);
    _endpoint.stop();  // releases serve(), which is blocked in receive()
}

void Component::serve() {
    Message message;
    while (_endpoint.receive(&message)) {
        if (message.size() < sizeof(Payload)) {
            continue;
        }
        Payload data;
        std::memcpy(&data, message.data(), sizeof(data));

        ++_received;
        if (data.vehicle < 32) {
            _peers |= 1u << data.vehicle;
        }
        if (data.kind == KIND_DATA && data.vehicle < MAX_VEHICLES && ntohs(data.port) < MAX_ROLES) {
            ++_readings[data.vehicle][ntohs(data.port)];
        }
        react(data);
    }
}

bool Component::send(const Payload &payload) {
    Message message(&payload, sizeof(payload));
    return _endpoint.send(&message);
}

void ECU::react(const Payload &data) {
    if (data.kind != KIND_DATA || ntohs(data.port) != ROLE_SENSOR) {
        return;
    }
    Payload reply = {};
    reply.kind = KIND_REPLY;
    reply.vehicle = static_cast<std::uint8_t>(vehicle());
    reply.origin = data.vehicle;
    reply.port = htons(port());
    reply.seq = data.seq;

    send(reply);
}
