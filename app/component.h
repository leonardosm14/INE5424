/**
 * component.h
 * INE5424
 *
 * A component of a vehicle: sensor, powertrain, ECU, actuator or fusor, each a
 * POSIX process with its own end-point. Each produces one TEDS type, answering
 * whoever is interested in it, and is itself interested in all five, so it
 * hears every component that shares its quadrant.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef APP_COMPONENT_H_
#define APP_COMPONENT_H_

#include <cstdint>
#include <random>
#include <vector>

#include "lib/include/stack.h"

// One port per role, the same number on every vehicle.
enum Role : Port {
    ROLE_SENSOR = 1,
    ROLE_POWERTRAIN = 2,
    ROLE_ECU = 3,
    ROLE_ACTUATOR = 4,
    ROLE_FUSOR = 5
};

const unsigned int MAX_VEHICLES = 16;
const unsigned int MAX_ROLES = ROLE_FUSOR + 1;

// The type each role produces, by port. The fleet checks a response's type
// against the port it came from.
const std::uint32_t TYPE_OF[MAX_ROLES] = {0, TEDS::TEMPERATURE, TEDS::ANGULAR_VELOCITY,
                                         TEDS::VOLTAGE, TEDS::PRESSURE, TEDS::DISTANCE};

// The launcher gives vehicle N the address 02:00:00:00:00:N.
inline unsigned int vehicle_of(const Message &message) {
    return message.origin().paddr.bytes()[Ethernet::ADDRESS_SIZE - 1];
}

class Component {
 public:
    Component(const char *role, Role port, unsigned int vehicle, std::uint32_t period_us);
    virtual ~Component() {
    }

    // Produces and listens for `seconds`, then reports what it heard.
    void run(unsigned int seconds);

 protected:
    virtual std::int32_t produce() = 0;

    virtual void react(const Smart::Reading &) {
    }

    // Printed after the run, so it costs the measurement nothing.
    virtual void report_latency() const {
    }

    long long age(const Smart::Reading &reading) const {
        return _smart.now() - reading.message.timestamp();
    }

    bool own(const Smart::Reading &reading) const {
        return reading.message.origin().paddr == _address.paddr();
    }

    unsigned int vehicle() const {
        return _vehicle;
    }

    std::int32_t random(std::int32_t min, std::int32_t max) {
        return std::uniform_int_distribution<std::int32_t>(min, max)(_random);
    }

 private:
    void serve();
    void report();

    // The span between arrivals sits next to the count because booting late
    // only shortens the count, while a lost response leaves a long interval.
    struct Source {
        unsigned int count;
        long long first;
        long long last;
    };

    const char *_role;
    Role _port;
    unsigned int _vehicle;
    std::uint32_t _period;
    std::mt19937 _random;
    Address _address;
    Smart _smart;
    unsigned int _received;
    // Responses whose type is not the one their origin's port produces.
    unsigned int _wrong_origin;
    // Responses from a quadrant other than this machine's.
    unsigned int _foreign;
    // Intervals between two responses of one source longer than the period
    // asked for allows: a response lost on the way.
    unsigned int _late;
    Position _start;
    std::uint32_t _peers;
    Source _heard[MAX_VEHICLES][MAX_ROLES];
};

// The sensor times how old responses are when they arrive: its own ECU's,
// through shared memory, and the other vehicles' sensors', across the network.
class Sensor : public Component {
 public:
    explicit Sensor(unsigned int vehicle) : Component("sensor", ROLE_SENSOR, vehicle, 500000) {
    }

 protected:
    std::int32_t produce() override {
        return random(-40, 120);  // celsius
    }

    void react(const Smart::Reading &reading) override;
    void report_latency() const override;

 private:
    struct Sample {
        bool inside;
        unsigned int seq;
        long long nanoseconds;
    };

    std::vector<Sample> _samples;
    unsigned int _from_ecu = 0;
    unsigned int _from_sensors[MAX_VEHICLES] = {};
};

class Powertrain : public Component {
 public:
    explicit Powertrain(unsigned int vehicle)
            : Component("powertrain", ROLE_POWERTRAIN, vehicle, 1000000) {
    }

 protected:
    std::int32_t produce() override {
        return random(0, 8000);  // rpm
    }
};

class ECU : public Component {
 public:
    explicit ECU(unsigned int vehicle) : Component("ecu", ROLE_ECU, vehicle, 1000000) {
    }

 protected:
    std::int32_t produce() override {
        return random(11000, 14500);  // battery, mV
    }
};

class Actuator : public Component {
 public:
    explicit Actuator(unsigned int vehicle) : Component("actuator", ROLE_ACTUATOR, vehicle, 1000000) {
    }

 protected:
    std::int32_t produce() override {
        return random(0, 9000);  // brake pressure, kPa
    }
};

class Fusor : public Component {
 public:
    explicit Fusor(unsigned int vehicle) : Component("fusor", ROLE_FUSOR, vehicle, 1000000) {
    }

 protected:
    std::int32_t produce() override {
        return random(0, 1000);  // distance to the nearest obstacle, cm
    }
};

#endif  // APP_COMPONENT_H_
