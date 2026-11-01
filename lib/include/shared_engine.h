/**
 * shared_engine.h
 * INE5424
 *
 * The second Engine: what a component's NIC runs on. It has no socket. A frame
 * goes to the mailbox of every other process of the vehicle, and the vehicle's
 * gateway, which is one of them, takes it to the wire when it is meant to leave.
 * The NIC above is the same NIC that ran over the socket in the first stage.
 * Every process of a vehicle has one, its gateway included.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef SHARED_ENGINE_H_
#define SHARED_ENGINE_H_

#include "lib/include/clock.h"
#include "lib/include/ethernet.h"
#include "lib/include/gps.h"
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

    // The clock is the VM's, in the kernel driver, and every process reads the
    // same one. The gate is the bus's, since it is the vehicle's processes that
    // wait on it together.
    long long clock_now() {
        return Clock::now();
    }

    long long kernel_time() {
        return Clock::kernel();
    }

    void adjust_clock(long long delta) {
        Clock::adjust(delta);
    }

    // The vehicle's position, in the kernel like the clock: every process of the
    // VM reads the same one.
    Position position() {
        return GPS::position();
    }

    void wait_synchronized() {
        _bus.wait_synchronized();
    }

    void synchronized() {
        _bus.synchronized();
    }

 private:
    Local_Bus _bus;
    Ethernet::Address _address;
};

#endif  // SHARED_ENGINE_H_
