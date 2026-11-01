/**
 * nic.h
 * INE5424
 *
 * NIC<Engine> dresses whatever transport Engine provides as an Ethernet
 * interface with a fixed buffer pool. Its own thread sleeps on the Engine's
 * arrival event, drains everything pending and hands each frame to the protocol
 * registered for its ethertype, so no layer above ever waits on a read.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef NIC_H_
#define NIC_H_

#include <arpa/inet.h>

#include <cstring>
#include <functional>
#include <mutex>
#include <thread>

#include "lib/include/buffer.h"
#include "lib/include/ethernet.h"
#include "lib/include/observer.h"
#include "lib/include/position.h"
#include "lib/include/utils/semaphore.h"
#include "lib/include/utils/statistics.h"
#include "lib/include/utils/traits.h"

template <typename Engine>
class NIC : public Ethernet,
            public Conditionally_Data_Observed<Buffer<Ethernet::Frame>, Ethernet::Protocol>,
            private Engine {
 public:
    static const unsigned int BUFFER_SIZE =
            Traits<NIC>::SEND_BUFFERS + Traits<NIC>::RECEIVE_BUFFERS;

    typedef Ethernet::Address Address;
    typedef Ethernet::Protocol Protocol_Number;
    typedef ::Buffer<Ethernet::Frame> Buffer;
    typedef Conditional_Data_Observer<Buffer, Ethernet::Protocol> Observer;
    typedef Conditionally_Data_Observed<Buffer, Ethernet::Protocol> Observed;

 protected:
    NIC() : _pool_exhausted(false), _running(true) {
    }

 public:
    ~NIC() {
        stop();
    }

    // In the specification, but not on the data path. The buffer-oriented calls
    // below are what the Protocol uses, and they keep one buffer end to end.
    int send(Address dst, Protocol_Number prot, const void *data, unsigned int size) {
        Buffer *buf = alloc(dst, prot, size);
        if (buf == nullptr) {
            return -1;
        }
        std::memcpy(buf->frame()->payload, data, size);
        int sent = send(buf);
        free(buf);
        return sent;
    }

    // Also in the specification, and left without a definition. A second reader
    // of the Engine would race the receive thread, and the address is whatever
    // the interface reports, so there is nothing to set. Calling either of them
    // fails at link time.
    int receive(Address *src, Protocol_Number *prot, void *data, unsigned int size);
    void address(Address address);

    Buffer *alloc(Address dst, Protocol_Number prot, unsigned int size) {
        if (size > Ethernet::MTU) {
            _statistics.tx_fail();
            return nullptr;
        }
        Buffer *buf = allocate_buffer(0, Traits<NIC>::SEND_BUFFERS);
        if (buf == nullptr) {
            _statistics.tx_fail();
            return nullptr;
        }
        buf->frame()->header.dst = dst;
        buf->frame()->header.src = Engine::address();
        buf->frame()->header.prot = htons(prot);
        buf->size(sizeof(Ethernet::Header) + size);
        return buf;
    }

    int send(Buffer *buf) {
        int sent = Engine::send(buf->frame(), buf->size());
        if (sent > 0) {
            _statistics.tx_ok(sent);
        } else {
            _statistics.tx_fail();
        }
        return sent;
    }

    void free(Buffer *buf) {
        // One release per holder; see buffer.h for why the slot counts them.
        if (buf->release() != 0) {
            return;
        }
        // If the receive half ran out, the drain gave up with frames still
        // waiting in the Engine, and once traffic stops no new arrival comes to
        // collect them. The flag covers the whole pool, so a returning send
        // buffer wakes the drain as well; it finds the receive half still full
        // and goes back to sleep.
        if (test_and_clear_pool_exhausted()) {
            Engine::signal_event();
        }
    }

    int unmarshal(Buffer *buf, Address *src, Address *dst, void *data, unsigned int size) {
        unsigned int payload_size = buf->size() - sizeof(Ethernet::Header);
        if (payload_size < size) {
            size = payload_size;
        }
        if (src != nullptr) {
            *src = buf->frame()->header.src;
        }
        if (dst != nullptr) {
            *dst = buf->frame()->header.dst;
        }
        std::memcpy(data, buf->frame()->payload, size);
        return size;
    }

    const Address &address() {
        return Engine::address();
    }

    const Statistics &statistics() {
        return _statistics;
    }

    // The machine's clock and the gate that keeps its agents quiet until the
    // clock is synchronised. They belong to the medium the machine's processes
    // share, so only the Protocol's bus NIC is ever asked.
    long long clock_now() {
        return Engine::clock_now();
    }

    long long kernel_time() {
        return Engine::kernel_time();
    }

    void adjust_clock(long long delta) {
        Engine::adjust_clock(delta);
    }

    Position position() {
        return Engine::position();
    }

    void wait_synchronized() {
        Engine::wait_synchronized();
    }

    void synchronized() {
        Engine::synchronized();
    }

    // Whether the buffer came from this NIC's pool, so a Protocol spanning two
    // NICs gives it back to the right one.
    bool owns(const Buffer *buf) const {
        return !std::less<const Buffer *>()(buf, _buffer) &&
               std::less<const Buffer *>()(buf, _buffer + BUFFER_SIZE);
    }

    using Observed::attach;
    using Observed::detach;

 protected:
    // Separate step, called by the facade once the whole stack exists. Any
    // earlier and it drains with no observers attached, dropping frames already
    // waiting in the Engine. Idempotent, so the facade can call it freely.
    void start() {
        std::call_once(_started, [this] {
            _receive_thread = std::thread(&NIC::receive_loop, this);
        });
    }

    // Symmetric to start(). After this nothing is notified any more, so no
    // observer can be reached while it is being destroyed. Idempotent.
    void stop() {
        set_running(false);
        if (_receive_thread.joinable()) {
            Engine::signal_event();
            _receive_thread.join();
        }
    }

 private:
    // Traits splits the pool in two halves and this honours them, because the
    // two ends fail differently: out of buffers the drain leaves the frame in
    // the Engine, while a send that cannot allocate loses the reading.
    Buffer *allocate_buffer(unsigned int first, unsigned int last) {
        std::lock_guard<std::mutex> lock(_pool_mutex);
        for (unsigned int i = first; i < last; ++i) {
            if (!_buffer[i].busy()) {
                _buffer[i].take();
                return &_buffer[i];
            }
        }
        return nullptr;
    }

    // The first drain is unconditional. An Engine can hold frames that arrived
    // before anything was there to be notified, the way a socket fills between
    // bind and O_ASYNC.
    void receive_loop() {
        while (running()) {
            drain();
            Engine::wait_event();
            if (!running()) {
                return;
            }
        }
    }

    void drain() {
        for (;;) {
            Buffer *buf = allocate_buffer(Traits<NIC>::SEND_BUFFERS, BUFFER_SIZE);
            if (buf == nullptr) {
                set_pool_exhausted(true);
                // a free() may have landed in between
                buf = allocate_buffer(Traits<NIC>::SEND_BUFFERS, BUFFER_SIZE);
                if (buf == nullptr) {
                    return;  // nothing lost, the frame stays in the Engine
                }
                set_pool_exhausted(false);
            }
            int received = Engine::receive(buf->frame(), sizeof(Ethernet::Frame));
            if (received <= 0) {
                if (received < 0) {
                    _statistics.rx_fail();
                }
                free(buf);
                return;
            }
            buf->size(received);
            _statistics.rx_ok(received);

            if (!Observed::notify(ntohs(buf->frame()->header.prot), buf)) {
                _statistics.rx_drop();
                free(buf);
            }
        }
    }

    bool running() {
        _state_mutex.p();
        bool result = _running;
        _state_mutex.v();
        return result;
    }

    void set_running(bool value) {
        _state_mutex.p();
        _running = value;
        _state_mutex.v();
    }

    // Reads the flag and clears it in one critical section, so a free() cannot
    // slip between the read and the clear and lose the wake-up it was for.
    bool test_and_clear_pool_exhausted() {
        _state_mutex.p();
        bool was = _pool_exhausted;
        _pool_exhausted = false;
        _state_mutex.v();
        return was;
    }

    void set_pool_exhausted(bool value) {
        _state_mutex.p();
        _pool_exhausted = value;
        _state_mutex.v();
    }

    Statistics _statistics;
    Buffer _buffer[BUFFER_SIZE];
    std::mutex _pool_mutex;
    bool _pool_exhausted;
    bool _running;
    Semaphore _state_mutex{1};
    std::once_flag _started;
    std::thread _receive_thread;
};

#endif  // NIC_H_
