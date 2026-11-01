/**
 * component.cpp
 * INE5424
 *
 * Copyright (c) 2026. All rights reserved.
 */

#include "app/component.h"

#include <chrono>
#include <cstdio>
#include <thread>

namespace {

long long monotonic_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
}

}  // namespace

Component::Component(const char *role, Role port, unsigned int vehicle, std::uint32_t period_us)
        : _role(role),
          _port(port),
          _vehicle(vehicle),
          _period(period_us),
          _random(vehicle * 16 + port),
          _address(local(port)),
          _smart(channel(), _address),
          _received(0),
          _wrong_origin(0),
          _foreign(0),
          _late(0),
          _peers(0),
          _heard{} {
}

void Component::run(unsigned int seconds) {
    std::printf("READY vm=%u port=%u role=%s\n", _vehicle, _port, _role);

    _start = _smart.position();
    _smart.produce(TYPE_OF[_port], [this] { return produce(); });
    for (unsigned int role = ROLE_SENSOR; role < MAX_ROLES; ++role) {
        _smart.subscribe(TYPE_OF[role], _period);
    }

    std::thread listener(&Component::serve, this);
    std::this_thread::sleep_for(std::chrono::seconds(seconds));
    _smart.stop();
    listener.join();

    report();
    report_latency();
}

void Component::serve() {
    const long long limit = _period * 1500LL;  // 1.5 periods, in ns
    // A producer that came up after this component asked only learns of it at
    // the next renewal, and until then answers on the others' periods.
    const long long learnt = Smart::RENEW_MS * 1000000LL + limit;
    Smart::Reading reading;
    while (_smart.receive(&reading)) {
        const Message::Origin &origin = reading.message.origin();
        ++_received;
        if (origin.port >= MAX_ROLES || TYPE_OF[origin.port] != reading.type) {
            ++_wrong_origin;
        }
        if (origin.position.quadrant() != _smart.position().quadrant()) {
            ++_foreign;
        }
        unsigned int vehicle = vehicle_of(reading.message);
        if (vehicle < 32) {
            _peers |= 1u << vehicle;
        }
        if (vehicle < MAX_VEHICLES && origin.port < MAX_ROLES) {
            Source &source = _heard[vehicle][origin.port];
            long long now = monotonic_ns();
            if (source.count == 0) {
                source.first = now;
            } else if (source.last - source.first >= learnt && now - source.last > limit) {
                ++_late;
            }
            source.last = now;
            ++source.count;
        }
        react(reading);
    }
}

// Five components share one serial console, so a report goes out in one write.
void Component::report() {
    char peers[128];
    unsigned int length = 0;
    for (unsigned int peer = 0; peer < 32; ++peer) {
        if ((_peers & (1u << peer)) == 0) {
            continue;
        }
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
            unsigned int count = _heard[vehicle][role].count;
            if (count == 0) {
                continue;
            }
            ++sources;
            if (scarcest == 0 || count < scarcest) {
                scarcest = count;
            }
        }
    }

    Position here = _smart.position();
    std::printf("RESULT vm=%u port=%u role=%s quad=%d x=%d y=%d start_quad=%d start_x=%d "
                "start_y=%d period_us=%u sent=%u received=%u sources=%u scarcest=%u late=%u "
                "wrong_origin=%u foreign=%u peers=%s\n",
                _vehicle, _port, _role, here.quadrant(), here.x(), here.y(), _start.quadrant(),
                _start.x(), _start.y(), _period, _smart.sent(), _received, sources, scarcest,
                _late, _wrong_origin, _foreign, peers);
}

void Sensor::react(const Smart::Reading &reading) {
    unsigned int from = vehicle_of(reading.message);
    Port port = reading.message.origin().port;
    if (own(reading) && port == ROLE_ECU) {
        _samples.push_back(Sample{true, _from_ecu++, age(reading)});
    } else if (!own(reading) && port == ROLE_SENSOR && from < MAX_VEHICLES) {
        _samples.push_back(Sample{false, _from_sensors[from]++, age(reading)});
    }
}

void Sensor::report_latency() const {
    for (const Sample &sample : _samples) {
        std::printf("LATENCY vm=%u inside=%d seq=%u ns=%lld\n", vehicle(), sample.inside,
                    sample.seq, sample.nanoseconds);
    }
}
