/**
 * component.cpp
 * INE5424
 */

#include "app/component.h"

#include <chrono>
#include <cstdio>
#include <thread>

Component::Component(const char *role, Role port, unsigned int vehicle, std::uint32_t period_us)
        : _role(role),
          _port(port),
          _vehicle(vehicle),
          _period(period_us),
          _random(vehicle * 16 + port),
          _address(local(port)),
          _smart(protocol(), _address) {
}

void Component::run(unsigned int seconds) {
    std::printf("READY vm=%u port=%u role=%s\n", _vehicle, _port, _role);
    _start = _smart.position();
    _smart.produce(TYPE_OF[_port], [this] { return produce(); });
    for (unsigned int role = ROLE_SENSOR; role < MAX_ROLES; ++role) {
        // The battery only matters inside the vehicle, so that interest, and
        // its answers, never leave it.
        Ethernet::Address whom =
                role == ROLE_ECU ? _address.paddr() : Ethernet::Address::BROADCAST;
        _smart.subscribe(TYPE_OF[role], _period, whom);
    }

    std::thread listener(&Component::serve, this);
    std::this_thread::sleep_for(std::chrono::seconds(seconds));
    _smart.stop();
    listener.join();

    report(seconds);
    report_latency();
}

void Component::serve() {
    Reading reading;
    while (_smart.receive(&reading)) {
        const Message::Origin &origin = reading.message.origin();
        ++_received;
        if (origin.port >= MAX_ROLES || TYPE_OF[origin.port] != reading.type) {
            ++_wrong_origin;
        }
        if (origin.position.quadrant() != _smart.position().quadrant()) {
            ++_foreign;
        }
        ++_from_quadrant[origin.position.quadrant()];
        unsigned int vehicle = vehicle_of(reading.message);
        if (vehicle < 32) {
            _peers |= 1u << vehicle;
        }
        if (vehicle < MAX_VEHICLES && origin.port < MAX_ROLES) {
            ++_heard[vehicle][origin.port];
        }
        react(reading);
    }
}

// One printf, since five processes share the console.
void Component::report(unsigned int seconds) {
    unsigned int sources = 0;
    unsigned int scarcest = 0;
    unsigned int most = 0;
    for (const auto &vehicle : _heard) {
        for (unsigned int count : vehicle) {
            if (count == 0) {
                continue;
            }
            ++sources;
            if (scarcest == 0 || count < scarcest) {
                scarcest = count;
            }
            if (count > most) {
                most = count;
            }
        }
    }
    Position here = _smart.position();
    std::printf("RESULT vm=%u port=%u role=%s quad=%d x=%d y=%d start_quad=%d start_x=%d "
                "start_y=%d seconds=%u period_us=%u sent=%u received=%u sources=%u scarcest=%u "
                "most=%u wrong_origin=%u foreign=%u from_quad=%u,%u,%u,%u peers=%s\n",
                _vehicle, _port, _role, here.quadrant(), here.x(), here.y(), _start.quadrant(),
                _start.x(), _start.y(), seconds, _period, _smart.sent(), _received, sources,
                scarcest, most, _wrong_origin, _foreign, _from_quadrant[1], _from_quadrant[2],
                _from_quadrant[3], _from_quadrant[4], list_of(_peers).c_str());
}

void Sensor::react(const Reading &reading) {
    unsigned int from = vehicle_of(reading.message);
    Port port = reading.message.origin().port;
    if (own(reading) && port == ROLE_ECU) {
        _samples.push_back(Sample{true, _from_ecu++, age(reading)});
    } else if (!own(reading) && port == ROLE_SENSOR && from < MAX_VEHICLES) {
        _samples.push_back(Sample{false, _from_sensor[from]++, age(reading)});
    }
}

void Sensor::report_latency() const {
    for (const Sample &sample : _samples) {
        std::printf("LATENCY vm=%u inside=%d seq=%u ns=%lld\n", vehicle(), sample.inside,
                    sample.seq, sample.nanoseconds);
    }
}
