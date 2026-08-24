/**
 * engine.h
 * INE5424
 *
 * Transport for the NIC: an AF_PACKET raw socket carrying complete Ethernet
 * frames, plus the asynchronous arrival notification. The kernel raises SIGIO
 * when a frame of our ethertype arrives; the handler only posts a semaphore,
 * which is the one thread-synchronisation primitive signal-safety(7) lists, and
 * the NIC's receive thread does the work - notifying takes a mutex, and
 * pthread_mutex_lock is not on that list.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef ENGINE_H_
#define ENGINE_H_

#include <atomic>

#include "lib/include/ethernet.h"
#include "lib/include/utils/semaphore.h"

class Engine {
 protected:
    Engine();
    ~Engine();

    int send(const void *frame, unsigned int size);

    // Returns the size of the next frame from a peer, 0 when the socket has
    // nothing pending, and -1 when the socket itself failed. Frames this host
    // put on the wire are dropped here, which is the single point every incoming
    // frame passes through before any layer above is told about it - and
    // therefore where a range criterion would go.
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

    static std::atomic<Engine *> _instance;
};

#endif  // ENGINE_H_
