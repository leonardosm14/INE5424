/**
 * shared_engine.h
 * INE5424
 *
 * The second Engine: what a component's NIC runs on. It has no socket. A frame
 * goes to the mailbox of every other process of the vehicle, and the vehicle's
 * gateway, which is one of them, takes it to the wire when it is meant to leave.
 * The NIC above is the same NIC that ran over the socket in the first stage.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef SHARED_ENGINE_H_
#define SHARED_ENGINE_H_

#include "lib/include/ethernet.h"
#include "lib/include/local_bus.h"
#include "lib/include/utils/traits.h"

class Shared_Engine {
 protected:
    // The vehicle's bus, and the MAC of the interface the gateway transmits
    // on, which is the address every process of the vehicle answers to.
    Shared_Engine();

    Shared_Engine(key_t key, const Ethernet::Address &address) : _bus(key), _address(address) {
    }

    int send(const void *frame, unsigned int size) {
        return _bus.produce(frame, size) ? static_cast<int>(size) : -1;
    }

    // Size of the next frame, 0 when the mailbox is empty. It never fails.
    int receive(void *frame, unsigned int) {
        return _bus.consume(frame);
    }

    const Ethernet::Address &address() const {
        return _address;
    }

    void wait_event() {
        _bus.arrival().p();
    }

    void signal_event() {
        _bus.arrival().v();
    }

    // The vehicle's shared clock offset, written by the gateway's PTP and read
    // by every process on the send path. It lives in the bus segment so all the
    // processes of the vehicle agree on the corrected time.
    long long clock_offset() {
        return _bus.clock_offset();
    }

    void adjust_clock(long long delta) {
        _bus.adjust_clock(delta);
    }

 private:
    Local_Bus _bus;
    Ethernet::Address _address;
};

#endif  // SHARED_ENGINE_H_
