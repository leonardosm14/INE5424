/**
 * component.h
 * INE5424
 *
 * A component of a vehicle: sensor, powertrain, ECU, actuator or fusor, each a
 * POSIX process with its own end-point. They all publish a reading on a period,
 * to everyone. The ECU also answers its own vehicle's sensor, addressed to it
 * alone, so the answer never leaves the vehicle.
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

// One port per role, the same number on every vehicle. It is the key an
// end-point registers under and the sender's identity in the header, and the
// uniform numbering is what lets an answer be addressed to a sender straight
// from the origin of its message.
enum Role : Port {
    ROLE_SENSOR = 1,
    ROLE_POWERTRAIN = 2,
    ROLE_ECU = 3,
    ROLE_ACTUATOR = 4,
    ROLE_FUSOR = 5
};

// The payload of M = {origin, timestamp, payload}: opaque bytes to the library.
// The vehicle and port in it are the test's own record of who sent a reading,
// never used to decide anything: the fleet checks them against the origin the
// library delivers, and the capture analysis against the Ethernet source.
// Multibyte fields are in network order.
struct Payload {
    std::uint8_t kind;
    std::uint8_t vehicle;
    std::uint16_t port;
    std::uint32_t seq;
    std::int32_t value;
} __attribute__((packed));

// This one is a plain aggregate, unlike the library's frame layouts, so packed
// really does apply. The assertion is what proves it did.
static_assert(sizeof(Payload) == 12, "the payload goes to the wire without padding");

enum Kind : std::uint8_t { KIND_DATA = 1, KIND_REPLY = 2, KIND_HELLO = 3 };

// Room for a reading from every component of every vehicle in the fleet.
const unsigned int MAX_VEHICLES = 16;
const unsigned int MAX_ROLES = ROLE_FUSOR + 1;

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
    virtual void react(const Message &, const Payload &) {
    }

    // Printed after the run, never during it, so it costs the measurement
    // nothing.
    virtual void report_latency() const {
    }

    // To everyone unless `to` names someone.
    bool send(const Payload &payload, const Message::Destination *to = nullptr);

    // How long ago the message was produced, on the clock it was stamped with.
    long long age(const Message &message) const {
        return _endpoint.now() - message.timestamp();
    }

    bool own(const Message &message) const {
        return message.origin().paddr == _address.paddr();
    }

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
    Address _address;
    Endpoint _endpoint;
    unsigned int _sent;
    unsigned int _received;
    // Messages whose origin, as the library delivered it, names a different
    // port than the one the sender wrote in the payload. The fleet fails unless
    // this ends at zero: it is how M = {origin, payload} gets checked end to end.
    unsigned int _wrong_origin;
    // Messages delivered from a quadrant other than this machine's. The library
    // drops them at the gateway, so the fleet fails unless this ends at zero.
    unsigned int _foreign;
    // Where the vehicle was when this component first published.
    Position _start;
    std::uint32_t _peers;
    Source _heard[MAX_VEHICLES][MAX_ROLES];
};

// The sensor times how old messages are when they arrive, from the timestamp the
// library stamped them with: its own ECU's answers, on the clock they share, and
// the other vehicles' sensor readings, on clocks the PTP synchronises.
class Sensor : public Component {
 public:
    explicit Sensor(unsigned int vehicle) : Component("sensor", ROLE_SENSOR, vehicle) {
    }

 protected:
    std::int32_t produce() override {
        return random(-40, 120);  // celsius
    }

    void react(const Message &message, const Payload &data) override;
    void report_latency() const override;

 private:
    struct Sample {
        bool inside;
        std::uint32_t seq;
        long long nanoseconds;
    };

    std::vector<Sample> _samples;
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

// The ECU answers its own vehicle's sensor readings, addressed to the sensor that
// sent each one, so the answer stays in shared memory.
class ECU : public Component {
 public:
    explicit ECU(unsigned int vehicle) : Component("ecu", ROLE_ECU, vehicle) {
    }

 protected:
    std::int32_t produce() override {
        return random(0, 100);  // load percentage
    }

    void react(const Message &message, const Payload &data) override;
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
