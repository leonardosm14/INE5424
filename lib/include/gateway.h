/**
 * gateway.h
 * INE5424
 *
 * The vehicle's gateway, its RCU: the one process of the vehicle that holds the
 * raw socket. It joins the local bus like any component and carries frames
 * between the two media. A frame a component sends goes to the wire unless it
 * is addressed to this vehicle's own MAC, which keeps it inside; a frame from
 * the wire goes to every process of the vehicle. Deciding whether a frame is
 * for them stays with each process's protocol.
 *
 * Wire is the transport to the other vehicles: Engine in the library, a stand-in
 * in the unit tests.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef GATEWAY_H_
#define GATEWAY_H_

#include <thread>

#include "lib/include/ethernet.h"
#include "lib/include/local_bus.h"
#include "lib/include/utils/semaphore.h"
#include "lib/include/utils/traits.h"

template <typename Wire>
class Gateway {
 public:
    explicit Gateway(key_t key = Traits<Local_Bus>::KEY)
            : _bus(key), _wire(&_bus.arrival()), _running(true), _thread(&Gateway::forward, this) {
    }

    // The thread stops before the wire and the bus it uses are destroyed, and
    // the wire, which uninstalls the SIGIO handler, goes before the bus whose
    // semaphore that handler posts.
    ~Gateway() {
        _state.p();
        _running = false;
        _state.v();
        _bus.arrival().v();
        _thread.join();
    }

    Gateway(const Gateway &) = delete;
    Gateway &operator=(const Gateway &) = delete;

 private:
    // Both media post the same semaphore, so one wait covers both, and each
    // wake-up drains both: a signal does not queue, and neither does a burst.
    // Nobody is left to tell when a send fails here, since the sender returned
    // long ago; the frame is lost the way it would be on a noisy wire.
    void forward() {
        Ethernet::Frame frame;
        while (running()) {
            for (;;) {
                int size = _bus.consume(&frame);
                if (size > 0) {
                    if (frame.header.dst != _wire.address()) {
                        _wire.send(&frame, size);
                    }
                    continue;
                }
                size = _wire.receive(&frame, sizeof(frame));
                if (size > 0) {
                    _bus.produce(&frame, size);
                    continue;
                }
                break;
            }
            _bus.arrival().p();
        }
    }

    bool running() {
        _state.p();
        bool result = _running;
        _state.v();
        return result;
    }

    Local_Bus _bus;
    Wire _wire;
    Semaphore _state{1};
    bool _running;
    std::thread _thread;
};

#endif  // GATEWAY_H_
