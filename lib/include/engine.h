/**
 * engine.h
 * INE5424
 *
 * Transport for the NIC: an AF_PACKET raw socket carrying whole Ethernet frames,
 * plus the arrival notification. The kernel raises SIGIO when a frame of our
 * ethertype shows up, the handler posts a semaphore and nothing else, and the
 * NIC's receive thread does the actual work.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef LIB_INCLUDE_ENGINE_H_
#define LIB_INCLUDE_ENGINE_H_

#include "lib/include/ethernet.h"
#include "lib/include/utils/semaphore.h"

class Engine {
 protected:
    Engine();
    ~Engine();

    int send(const void *frame, unsigned int size);

    // Size of the next frame from a peer, 0 when the socket is empty, -1 when
    // the socket failed. Frames this host sent are dropped here. Every incoming
    // frame passes through this one point, so a range check would go here.
    int receive(void *frame, unsigned int size);

    const Ethernet::Address &address() const;

    void wait_event();
    void signal_event();

 private:
    static void handle_sigio(int sig);

    int _socket;
    int _ifindex;
    Ethernet::Address _address;
    Semaphore _event;

    static Engine *_instance;
};

#endif  // LIB_INCLUDE_ENGINE_H_
