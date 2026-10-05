/**
 * engine.h
 * INE5424
 *
 * The raw socket to the other vehicles, dressed as an Engine the NIC can run
 * on, exactly like Shared_Engine is for the local bus. It is an AF_PACKET
 * socket carrying whole Ethernet frames plus its own arrival event: the kernel
 * raises SIGIO when a frame of our ethertype shows up and the handler posts the
 * semaphore the NIC's receive thread sleeps on. Only the vehicle's gateway puts
 * a NIC on this engine; its components run their NIC on Shared_Engine instead.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef ENGINE_H_
#define ENGINE_H_

#include "lib/include/ethernet.h"
#include "lib/include/utils/semaphore.h"

class Engine {
 protected:
    Engine();
    ~Engine();

    int send(const void *frame, unsigned int size);

    // Size of the next frame from another vehicle, 0 when the socket is empty,
    // -1 when it failed. Frames this vehicle sent are dropped here.
    int receive(void *frame, unsigned int size);

    const Ethernet::Address &address() const;

    // The NIC's receive thread sleeps in wait_event() until SIGIO, or until the
    // NIC wakes it itself through signal_event(): the same two calls it makes on
    // Shared_Engine.
    void wait_event();
    void signal_event();

    // The socket side carries no shared clock: the PTP offset lives on the bus,
    // where every process of the vehicle reads it. Frames crossing the wire are
    // already stamped by the originating component's Protocol and bridged
    // verbatim, so nothing is ever stamped here.
    long long clock_offset() const {
        return 0;
    }
    void adjust_clock(long long) {
    }

 public:
    Engine(const Engine &) = delete;
    Engine &operator=(const Engine &) = delete;

 private:
    static void handle_sigio(int sig);

    int _socket;
    int _ifindex;
    Ethernet::Address _address;
    Semaphore _arrival{0};
};

#endif  // ENGINE_H_
