/**
 * engine.h
 * INE5424
 *
 * The raw socket to the other vehicles, dressed as an Engine the NIC can run
 * on, exactly like Shared_Engine is for the local bus. It is an AF_PACKET
 * socket carrying whole Ethernet frames plus its own arrival event: the kernel
 * raises SIGIO when a frame of our ethertype shows up and the handler posts the
 * semaphore the NIC's receive thread sleeps on. Only a process holding the
 * gateway's or the RSU's address puts a second NIC on this engine; every
 * process runs its first NIC on Shared_Engine.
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
