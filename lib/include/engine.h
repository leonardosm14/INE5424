/**
 * engine.h
 * INE5424
 *
 * Transport for the NIC, with two media. Between VMs it is an AF_PACKET raw
 * socket carrying whole Ethernet frames; between processes of the same VM it is
 * the shared-memory bus of local_bus.h. Both post the same arrival semaphore, so
 * the NIC above does not know which medium a frame came from.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef ENGINE_H_
#define ENGINE_H_

#include "lib/include/ethernet.h"
#include "lib/include/local_bus.h"

class Engine {
 protected:
    Engine();
    ~Engine();

    // A frame addressed to this host's own MAC stays inside the vehicle and only
    // goes to the siblings; a broadcast goes to them and to the wire. -1 when a
    // sibling's mailbox was full, even if the wire took the frame.
    int send(const void *frame, unsigned int size);

    // Size of the next frame from a peer, 0 when both media are empty, -1 when
    // the socket failed. Frames this host sent are dropped here.
    int receive(void *frame, unsigned int size);

    const Ethernet::Address &address() const;

    void wait_event();
    void signal_event();

 private:
    static void handle_sigio(int sig);

    Local_Bus _bus;
    int _socket;
    int _ifindex;
    Ethernet::Address _address;
};

#endif  // ENGINE_H_
