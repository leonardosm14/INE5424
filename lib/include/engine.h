/**
 * engine.h
 * INE5424
 *
 * The raw socket between vehicles: an AF_PACKET socket carrying whole Ethernet
 * frames, plus the arrival notification. The kernel raises SIGIO when a frame
 * of our ethertype shows up, and the handler posts the semaphore it was given
 * and does nothing else. Only the vehicle's gateway holds one, and uses it
 * directly: in the first stage it was the Engine under the NIC, and now the NIC
 * runs on Shared_Engine, so it takes the semaphore to post instead of keeping
 * one of its own.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef ENGINE_H_
#define ENGINE_H_

#include "lib/include/ethernet.h"
#include "lib/include/utils/semaphore.h"

class Engine {
 public:
    // SIGIO posts `arrival`, so whoever waits on it wakes for the wire too.
    explicit Engine(Semaphore *arrival);
    ~Engine();

    Engine(const Engine &) = delete;
    Engine &operator=(const Engine &) = delete;

    int send(const void *frame, unsigned int size);

    // Size of the next frame from another vehicle, 0 when the socket is empty,
    // -1 when it failed. Frames this vehicle sent are dropped here.
    int receive(void *frame, unsigned int size);

    const Ethernet::Address &address() const;

 private:
    static void handle_sigio(int sig);

    int _socket;
    int _ifindex;
    Ethernet::Address _address;
};

#endif  // ENGINE_H_
