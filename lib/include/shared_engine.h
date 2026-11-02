/**
 * shared_engine.h
 * INE5424
 *
 * The Engine every process of a vehicle runs its NIC on: the local bus. It
 * also gives the NIC the VM's clock, position and synchronisation gate, which
 * all processes share.
 */

#ifndef SHARED_ENGINE_H_
#define SHARED_ENGINE_H_

#include "lib/include/clock.h"
#include "lib/include/ethernet.h"
#include "lib/include/gps.h"
#include "lib/include/local_bus.h"

class Shared_Engine {
 protected:
    // The vehicle's bus, answering to the MAC of the interface.
    Shared_Engine();

    Shared_Engine(key_t key, const Ethernet::Address &address) : _bus(key), _address(address) {
    }

    int send(const void *frame, unsigned int size) {
        return _bus.produce(frame, size) ? static_cast<int>(size) : -1;
    }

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

    long long clock_now() {
        return Clock::now();
    }
    long long kernel_time() {
        return Clock::kernel();
    }
    void adjust_clock(long long delta) {
        Clock::adjust(delta);
    }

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
