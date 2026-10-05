/**
 * gateway.h
 * INE5424
 *
 * The vehicle's gateway, its RCU: the one process of the vehicle that holds the
 * raw socket. It is not a forwarder of its own any more; it is just the process
 * that runs a Protocol over both media at once. That Protocol, built with a
 * second NIC for the wire, is where frames are routed between the vehicle's bus
 * and the other vehicles. Building the two NICs and the Protocol is the whole
 * job: the NICs' own receive threads drive the bridging, so there is no loop to
 * run here.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef GATEWAY_H_
#define GATEWAY_H_

#include "lib/include/engine.h"
#include "lib/include/nic.h"
#include "lib/include/protocol.h"
#include "lib/include/shared_engine.h"

// NIC's start()/stop() are protected, so each medium is a trivial subclass that
// re-exposes them, the same way the component stack does for its own NIC.
class Gateway_Local_NIC : public NIC<Shared_Engine> {
 public:
    using NIC::start;
    using NIC::stop;
};

class Gateway_Wire_NIC : public NIC<Engine> {
 public:
    using NIC::start;
    using NIC::stop;
};

class Vehicle_Gateway {
 public:
    // The Protocol spanning the bus and the wire. A different type from the
    // components' Channel, so it carries its own statics; they run in separate
    // processes regardless.
    typedef Protocol<Gateway_Local_NIC, Gateway_Wire_NIC> Bridge;

    // The receive threads start once both NICs and the Protocol exist, so no
    // frame is drained before the Protocol is there to route it.
    Vehicle_Gateway() : _bridge(&_local, &_wire) {
        _local.start();
        _wire.start();
    }

    // The threads stop before the NICs they drain cease to exist.
    ~Vehicle_Gateway() {
        _local.stop();
        _wire.stop();
    }

    Vehicle_Gateway(const Vehicle_Gateway &) = delete;
    Vehicle_Gateway &operator=(const Vehicle_Gateway &) = delete;

 private:
    Gateway_Local_NIC _local;
    Gateway_Wire_NIC _wire;
    Bridge _bridge;
};

#endif  // GATEWAY_H_
