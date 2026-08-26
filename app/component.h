/**
 * component.h
 * INE5424 - P1 (Stage 1)
 *
 * A component of a vehicle - sensor, powertrain, ECU, actuator, fusor - each
 * one a POSIX process with its own communication end-point. Every component
 * publishes its reading periodically; the ECU is the one that acknowledges the
 * readings of other vehicles' sensors, and it is that request/response pair the
 * latency measurement is taken from.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef APP_COMPONENT_H_
#define APP_COMPONENT_H_

#include <time.h>

#include <cstdint>
#include <random>

#include "lib/include/stack.h"

// One port per role, identical on every vehicle, so any vehicle can address any
// component of any other without looking anything up.
enum Role : Port {
    ROLE_SENSOR = 1,
    ROLE_POWERTRAIN = 2,
    ROLE_ECU = 3,
    ROLE_ACTUATOR = 4,
    ROLE_FUSOR = 5
};

// The payload is opaque to the library: in this stage a message is M = {.*}, so
// identifying who sent what is the application's job, and it travels in these
// bytes. Multibyte fields go in network order.
struct Payload {
    std::uint8_t kind;
    std::uint8_t vehicle;
    std::uint8_t origin;
    std::uint16_t port;
    std::uint32_t seq;
    std::int32_t value;
} __attribute__((packed));

// Unlike the frame layouts of the library, this one is a plain aggregate, so the
// attribute really does apply - and the assertion is what says it did.
static_assert(sizeof(Payload) == 13, "the payload goes to the wire without padding");

enum Kind : std::uint8_t { KIND_DATA = 1, KIND_REPLY = 2, KIND_HELLO = 3 };

// Room for the readings of every component of every vehicle the fleet can have.
const unsigned int MAX_VEHICLES = 16;
const unsigned int MAX_ROLES = ROLE_FUSOR + 1;

// The vehicle is an agent in its own right, and it needs a port like any other.
// It sits past the component roles, so nothing indexes the readings table with
// it and a vehicle's announcement is never mistaken for a reading.
const Port PORT_VEHICLE = ROLE_FUSOR + 1;

// One reading, and one announcement, per second.
const long PERIOD_NS = 1000L * 1000 * 1000;

// An absolute deadline does not drift, unlike sleeping for an interval, and a
// signal - SIGIO arrives on every frame - costs it nothing: the deadline is
// still the same on the way back in, which is what the EINTR loop in
// wait_until() relies on. Both agents that publish periodically use these.
void advance(timespec *deadline, long nanoseconds);
void wait_until(const timespec &deadline);

class Component {
 public:
    Component(const char *role, Role port, unsigned int vehicle);
    virtual ~Component() {
    }

    // Publishes `messages` readings while answering whatever arrives, then
    // reports what it heard and leaves.
    void run(unsigned int messages);

 protected:
    virtual std::int32_t produce() = 0;

    // What this role does with a message from another vehicle. Most roles only
    // listen; the one that answers overrides this.
    virtual void react(const Payload &) {
    }

    bool send(const Payload &payload);

    Role port() const {
        return _port;
    }
    unsigned int vehicle() const {
        return _vehicle;
    }

    std::int32_t random(std::int32_t min, std::int32_t max) {
        return std::uniform_int_distribution<std::int32_t>(min, max)(_random);
    }

 private:
    void publish(unsigned int messages);
    void serve();
    void report() const;

    // What was heard from one remote component. The span of sequence numbers is
    // kept next to the count because a late start and a lost reading look the
    // same in a total: starting late moves `first`, losing one leaves a hole.
    struct Source {
        std::uint32_t first;
        std::uint32_t last;
        std::uint16_t count;
    };

    const char *_role;
    Role _port;
    unsigned int _vehicle;
    std::mt19937 _random;
    Endpoint _endpoint;
    unsigned int _sent;
    unsigned int _received;
    std::uint32_t _peers;
    Source _heard[MAX_VEHICLES][MAX_ROLES];
};

class Sensor : public Component {
 public:
    explicit Sensor(unsigned int vehicle) : Component("sensor", ROLE_SENSOR, vehicle) {
    }

 protected:
    std::int32_t produce() override {
        return random(-40, 120);  // celsius
    }
};

class Powertrain : public Component {
 public:
    explicit Powertrain(unsigned int vehicle) : Component("powertrain", ROLE_POWERTRAIN, vehicle) {
    }

 protected:
    std::int32_t produce() override {
        return random(0, 8000);  // rpm
    }
};

// The ECU acknowledges the sensor readings of the other vehicles. That pair -
// one reading, one acknowledgement carrying the same sequence number - is what
// the capture analysis matches to measure round-trip latency.
class ECU : public Component {
 public:
    explicit ECU(unsigned int vehicle) : Component("ecu", ROLE_ECU, vehicle) {
    }

 protected:
    std::int32_t produce() override {
        return random(0, 100);  // load percentage
    }

    void react(const Payload &data) override;
};

class Actuator : public Component {
 public:
    explicit Actuator(unsigned int vehicle) : Component("actuator", ROLE_ACTUATOR, vehicle) {
    }

 protected:
    std::int32_t produce() override {
        return random(-45, 45);  // steering degrees
    }
};

class Fusor : public Component {
 public:
    explicit Fusor(unsigned int vehicle) : Component("fusor", ROLE_FUSOR, vehicle) {
    }

 protected:
    std::int32_t produce() override {
        return random(0, 1000);  // distance to the nearest obstacle, in cm
    }
};

#endif  // APP_COMPONENT_H_
