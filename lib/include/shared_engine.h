/**
 * shared_engine.h
 * INE5424
 *
 * The Engine every process of a vehicle runs its NIC on: the local bus. Being
 * the bus, it also has the gate that holds the vehicle's processes until the
 * clock is synchronised.
 */

#ifndef SHARED_ENGINE_H_
#define SHARED_ENGINE_H_

#include "lib/include/ethernet.h"
#include "lib/include/local_bus.h"

class Shared_Engine : protected Local_Bus {
 protected:
    // The vehicle's bus, answering to the MAC of the interface.
    Shared_Engine();

    Shared_Engine(key_t key, const Ethernet::Address &address) : Local_Bus(key), _address(address) {
    }

    int send(const void *frame, unsigned int size) {
        return produce(frame, size) ? static_cast<int>(size) : -1;
    }

    int receive(void *frame, unsigned int) {
        return consume(frame);
    }

    const Ethernet::Address &address() const {
        return _address;
    }

    void wait_event() {
        arrival().p();
    }
    void signal_event() {
        arrival().v();
    }

 private:
    Ethernet::Address _address;
};

#endif  // SHARED_ENGINE_H_
