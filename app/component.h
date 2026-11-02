/**
 * component.h
 * INE5424
 *
 * A vehicle component, one process each. It produces one TEDS type and wants
 * all five, so it hears every component that shares its quadrant.
 */

#ifndef APP_COMPONENT_H_
#define APP_COMPONENT_H_

#include <cstdint>
#include <random>
#include <string>
#include <vector>

#include "lib/include/stack.h"

enum Role : Protocol<>::Port {
    ROLE_SENSOR = 1,
    ROLE_POWERTRAIN = 2,
    ROLE_ECU = 3,
    ROLE_ACTUATOR = 4,
    ROLE_FUSOR = 5
};

const unsigned int MAX_VEHICLES = 16;
const unsigned int MAX_ROLES = ROLE_FUSOR + 1;

// What each role produces, by port.
const std::uint32_t TYPE_OF[MAX_ROLES] = {0, TEDS::TEMPERATURE, TEDS::ANGULAR_VELOCITY,
                                         TEDS::VOLTAGE, TEDS::PRESSURE, TEDS::DISTANCE};

// The launcher gives vehicle N the MAC 02:00:00:00:00:N.
inline unsigned int vehicle_of(const Message &message) {
    return message.origin().paddr.bytes()[Ethernet::ADDRESS_SIZE - 1];
}

// "1,4,7" for the bits set.
inline std::string list_of(std::uint32_t bits) {
    std::string list;
    for (unsigned int bit = 0; bit < 32; ++bit) {
        if (bits & (1u << bit)) {
            list += (list.empty() ? "" : ",") + std::to_string(bit);
        }
    }
    return list;
}

class Component {
 public:
    typedef Smart_Data<Protocol<>>::Reading Reading;

    Component(const char *role, Role port, unsigned int vehicle, std::uint32_t period_us);
    virtual ~Component() {
    }

    // Produces and listens for `seconds`, then reports.
    void run(unsigned int seconds);

 protected:
    virtual std::int32_t produce() = 0;
    virtual void react(const Reading &) {
    }
    virtual void report_latency() const {
    }

    long long age(const Reading &reading) const {
        return _smart.now() - reading.message.timestamp();
    }
    bool own(const Reading &reading) const {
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
    Protocol<>::Address _address;
    Smart_Data<Protocol<>> _smart;
    Position _start;
    unsigned int _received = 0;
    unsigned int _wrong_origin = 0;  // type not the one the origin's port produces
    unsigned int _foreign = 0;       // from another quadrant
    unsigned int _late = 0;          // longer than 1.5 periods since the last one
    std::uint32_t _peers = 0;
    Source _heard[MAX_VEHICLES][MAX_ROLES] = {};
};

// Times its own ECU's responses (shared memory) and other vehicles' sensors'
// (network).
class Sensor : public Component {
 public:
    explicit Sensor(unsigned int vehicle) : Component("sensor", ROLE_SENSOR, vehicle, 500000) {
    }

 protected:
    std::int32_t produce() override {
        return random(-40, 120);  // celsius
    }
    void react(const Reading &reading) override;
    void report_latency() const override;

 private:
    struct Sample {
        bool inside;
        unsigned int seq;
        long long nanoseconds;
    };

    std::vector<Sample> _samples;
    unsigned int _from_ecu = 0;
    unsigned int _from_sensor[MAX_VEHICLES] = {};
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
    explicit Actuator(unsigned int vehicle)
            : Component("actuator", ROLE_ACTUATOR, vehicle, 1000000) {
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
        return random(0, 1000);  // nearest obstacle, cm
    }
};

#endif  // APP_COMPONENT_H_
