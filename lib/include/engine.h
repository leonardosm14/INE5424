/**
 * engine.h
 * INE5424
 *
 * The raw AF_PACKET socket between machines, as an Engine for NIC. SIGIO
 * posts the semaphore the NIC's receive thread sleeps on.
 */

#ifndef ENGINE_H_
#define ENGINE_H_

#include "lib/include/ethernet.h"
#include "lib/include/utils/semaphore.h"

class Engine {
 public:
    Engine(const Engine &) = delete;
    Engine &operator=(const Engine &) = delete;

 protected:
    Engine();
    ~Engine();

    int send(const void *frame, unsigned int size);

    // Size of the next frame, 0 when there is none, -1 on error.
    int receive(void *frame, unsigned int size);

    const Ethernet::Address &address() const {
        return _address;
    }

    void wait_event() {
        _arrival.p();
    }
    void signal_event() {
        _arrival.v();
    }

 private:
    static void handle_sigio(int);

    int _socket;
    int _ifindex;
    Ethernet::Address _address;
    Semaphore _arrival{0};
};

#endif  // ENGINE_H_
