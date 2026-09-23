/**
 * component.h
 * INE5424
 *
 * A component of a vehicle: sensor, powertrain, ECU, actuator or fusor, each a
 * POSIX process with its own end-point. They all publish a reading on a period.
 * The ECU also answers every sensor reading, its own vehicle's included, and
 * those question/answer pairs are what both latency measurements come from.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef APP_COMPONENT_H_
#define APP_COMPONENT_H_

#include <time.h>

#include <cstdint>
#include <random>
#include <vector>

#include "lib/include/stack.h"

// One port per role, the same number on every vehicle. Here it serves as the
// key an end-point registers under and as the sender's identity in the header;
// every frame still goes to the logical broadcast port. Keeping the numbering
// uniform is what would let one vehicle form another's address directly, with
// no lookup, once anything needs to.
enum Role : Port {
    ROLE_SENSOR = 1,
    ROLE_POWERTRAIN = 2,
    ROLE_ECU = 3,
    ROLE_ACTUATOR = 4,
    ROLE_FUSOR = 5
};

// The payload of M = {origin, payload}: opaque bytes to the library. The vehicle
// and port in it are the application's own record of who sent a reading, which
// the capture analysis reads straight off the wire. The stamp is taken from the
// sender's CLOCK_MONOTONIC and an answer carries it back unchanged, so the
// sender can time the round trip without keeping anything between its threads.
// Multibyte fields are in network order.
struct Payload {
    std::uint8_t kind;
    std::uint8_t vehicle;
    std::uint8_t origin;
    std::uint16_t port;
    std::uint32_t seq;
    std::int32_t value;
    std::uint64_t stamp;
} __attribute__((packed));

// This one is a plain aggregate, unlike the library's frame layouts, so packed
// really does apply. The assertion is what proves it did.
static_assert(sizeof(Payload) == 21, "the payload goes to the wire without padding");

enum Kind : std::uint8_t { KIND_DATA = 1, KIND_REPLY = 2, KIND_HELLO = 3 };

// Room for a reading from every component of every vehicle in the fleet.
const unsigned int MAX_VEHICLES = 16;
const unsigned int MAX_ROLES = ROLE_FUSOR + 1;

// The vehicle is an agent too and needs a port like anyone else. It sits past
// the component roles so it never indexes the readings table, which keeps an
// announcement from being counted as a reading.
const Port PORT_VEHICLE = ROLE_FUSOR + 1;

// One reading, and one announcement, per second.
const long PERIOD_NS = 1000L * 1000 * 1000;

// An absolute deadline does not drift the way sleeping for an interval does,
// and a signal costs it nothing, which matters in the vehicle's process, where
// the gateway catches SIGIO on every frame from the wire: the deadline is
// unchanged on the way back in, and that is what the EINTR loop in wait_until()
// counts on. Both periodic agents use these.
void advance(timespec *deadline, long nanoseconds);
void wait_until(const timespec &deadline);

class Component {
 public:
    Component(const char *role, Role port, unsigned int vehicle);
    virtual ~Component() {
    }

    // Publishes `messages` readings while answering whatever shows up, then
    // reports what it heard and leaves.
    void run(unsigned int messages);

 protected:
    virtual std::int32_t produce() = 0;

    // What this role does with a message it hears. Most only listen; the ones
    // that answer or time an answer override this.
    virtual void react(const Payload &) {
    }

    // Printed after the run, never during it, so it costs the measurement
    // nothing.
    virtual void report_latency() const {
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

    // What was heard from one other component. The span of sequence numbers
    // sits next to the count because a late start and a lost reading look alike
    // in a total: booting late moves `first`, a loss leaves a hole.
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
    // Messages whose origin, as the library delivered it, names a different
    // port than the one the sender wrote in the payload. The fleet fails unless
    // this ends at zero: it is how M = {origin, payload} gets checked end to end.
    unsigned int _wrong_origin;
    std::uint32_t _peers;
    Source _heard[MAX_VEHICLES][MAX_ROLES];
};

// The sensor times the answer of its own vehicle's ECU, which travels through
// shared memory both ways. Both ends read the same clock, so that round trip is
// measured here; the one between vehicles comes from the captures.
class Sensor : public Component {
 public:
    explicit Sensor(unsigned int vehicle) : Component("sensor", ROLE_SENSOR, vehicle) {
    }

 protected:
    std::int32_t produce() override {
        return random(-40, 120);  // celsius
    }

    void react(const Payload &data) override;
    void report_latency() const override;

 private:
    struct Sample {
        std::uint32_t seq;
        std::int64_t nanoseconds;
    };

    std::vector<Sample> _local;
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

// The ECU answers every sensor reading. The capture analysis pairs a reading with
// the answers of the other vehicles' ECUs, and the sensor itself times the one
// from its own vehicle.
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
