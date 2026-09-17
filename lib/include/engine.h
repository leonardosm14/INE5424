/**
 * engine.h
 * INE5424
 *
 * Transport for the NIC. Between VMs it is an AF_PACKET raw socket carrying
 * whole Ethernet frames; between processes of the same VM it is a shared-memory
 * producer/consumer bus. Both feed the same arrival event, so the NIC above
 * does not know which medium a frame came from.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef ENGINE_H_
#define ENGINE_H_

#include "lib/include/ethernet.h"

class Engine {
 protected:
    Engine();
    ~Engine();

    int send(const void *frame, unsigned int size);

    // Size of the next frame from a peer, 0 when both media are empty, -1 when
    // the socket failed. Frames this host sent are dropped here.
    int receive(void *frame, unsigned int size);

    const Ethernet::Address &address() const;

    void wait_event();
    void signal_event();

 private:
    struct Local_Bus;

    static void handle_sigio(int sig);

    void open_local_bus();
    void close_local_bus();
    int produce_local(const void *frame, unsigned int size);
    int consume_local(void *frame, unsigned int size);

    int _socket;
    int _ifindex;
    Ethernet::Address _address;
    int _shm;
    Local_Bus *_bus;
    unsigned int _slot;
};

#endif  // ENGINE_H_
