/**
 * component.cpp
 * INE5424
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

void advance(timespec *deadline, long nanoseconds) {
    deadline->tv_nsec += nanoseconds;
    while (deadline->tv_nsec >= 1000L * 1000 * 1000) {
        deadline->tv_nsec -= 1000L * 1000 * 1000;
        ++deadline->tv_sec;
    }
}

// clock_nanosleep returns the error instead of setting errno, and an absolute
// sleep cut short by a signal does not resume by itself.
void wait_until(const timespec &deadline) {
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &deadline, nullptr) == EINTR) {
    }
}

namespace {

std::int32_t to_network(std::int32_t value) {
    return static_cast<std::int32_t>(htonl(static_cast<std::uint32_t>(value)));
}

}  // namespace

Component::Component(const char *role, Role port, unsigned int vehicle)
        : _role(role),
          _port(port),
          _vehicle(vehicle),
          _random(vehicle * 16 + port),
          _address(local(port)),
          _endpoint(channel(), _address),
          _sent(0),
          _received(0),
          _wrong_origin(0),
          _foreign(0),
          _peers(0),
          _heard{} {
}

void Component::run(unsigned int messages) {
    std::printf("READY vm=%u port=%u role=%s\n", _vehicle, _port, _role);

    std::thread publisher(&Component::publish, this, messages);
    serve();
    publisher.join();

    report();
    report_latency();
}

// Five components share one serial console, so a report goes out as one line in
// one write rather than being built up by successive printfs.
void Component::report() const {
    char peers[128];
    unsigned int length = 0;
    for (unsigned int peer = 0; peer < 32; ++peer) {
        if ((_peers & (1u << peer)) == 0) {
            continue;
        }
        // snprintf returns the length the output would have had, not what fit,
        // so on truncation stop here instead of pushing the cursor past the end
        // of the array.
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
    unsigned int gaps = 0;
    for (unsigned int vehicle = 0; vehicle < MAX_VEHICLES; ++vehicle) {
        for (unsigned int role = 0; role < MAX_ROLES; ++role) {
            const Source &source = _heard[vehicle][role];
            if (source.count == 0) {
                continue;
            }
            ++sources;
            if (scarcest == 0 || source.count < scarcest) {
                scarcest = source.count;
            }
            // Every sequence between the first and the last heard should be
            // there. Boot skew cannot explain a hole, it only moves the first
            // one. This compares counts, so a duplicate would hide a loss; the
            // only frame that ever comes back twice is our own echo, and the
            // library drops that one by source address.
            unsigned int span = source.last - source.first + 1;
            if (span > source.count) {
                gaps += span - source.count;
            }
        }
    }

    Position pos = _endpoint.position();
    std::printf("RESULT vm=%u port=%u role=%s quad=%d x=%d y=%d start_quad=%d start_x=%d "
                "start_y=%d sent=%u received=%u sources=%u scarcest=%u gaps=%u wrong_origin=%u "
                "foreign=%u peers=%s\n",
                _vehicle, _port, _role, pos.quadrant(), pos.x(), pos.y(), _start.quadrant(),
                _start.x(), _start.y(), _sent, _received, sources, scarcest, gaps, _wrong_origin,
                _foreign, peers);
}

void Component::publish(unsigned int messages) {
    timespec deadline;
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    _start = _endpoint.position();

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

        advance(&deadline, PERIOD_NS);
        wait_until(deadline);
    }

    std::printf("DONE vm=%u port=%u sent=%u\n", _vehicle, _port, _sent);
    _endpoint.stop();  // wakes serve(), which is sitting in receive()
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
        if (message.origin().port != ntohs(data.port)) {
            ++_wrong_origin;
        }
        if (message.origin().position.quadrant() != _endpoint.position().quadrant()) {
            ++_foreign;
        }
        if (data.vehicle < 32) {
            _peers |= 1u << data.vehicle;
        }
        if (data.kind == KIND_DATA && data.vehicle < MAX_VEHICLES && ntohs(data.port) < MAX_ROLES) {
            Source &source = _heard[data.vehicle][ntohs(data.port)];
            std::uint32_t seq = ntohl(data.seq);
            if (source.count == 0 || seq < source.first) {
                source.first = seq;
            }
            if (source.count == 0 || seq > source.last) {
                source.last = seq;
            }
            ++source.count;
        }
        react(message, data);
    }
}

bool Component::send(const Payload &payload, const Message::Destination *to) {
    Message message(&payload, sizeof(payload));
    if (to != nullptr) {
        message.destination(to->paddr, to->port);
    }
    return _endpoint.send(&message);
}

// Only its own vehicle's sensor: a component of another vehicle cannot be
// addressed, since everything between vehicles goes to everyone.
void ECU::react(const Message &message, const Payload &data) {
    if (data.kind != KIND_DATA || message.origin().port != ROLE_SENSOR || !own(message)) {
        return;
    }
    Payload reply = {};
    reply.kind = KIND_REPLY;
    reply.vehicle = static_cast<std::uint8_t>(vehicle());
    reply.port = htons(port());
    reply.seq = data.seq;

    send(reply, &message.origin());
}

// Two ages, on the clock the library stamps with: its own ECU's answer, which
// crossed shared memory, and the other vehicles' sensor readings, which crossed
// the network and arrive on clocks the PTP keeps together.
void Sensor::react(const Message &message, const Payload &data) {
    bool answer = data.kind == KIND_REPLY;
    bool remote_reading = data.kind == KIND_DATA && message.origin().port == ROLE_SENSOR &&
                          !own(message);
    if (answer || remote_reading) {
        _samples.push_back(Sample{answer, ntohl(data.seq), age(message)});
    }
}

void Sensor::report_latency() const {
    for (const Sample &sample : _samples) {
        std::printf("LATENCY vm=%u inside=%d seq=%u ns=%lld\n", vehicle(), sample.inside,
                    sample.seq, sample.nanoseconds);
    }
}
