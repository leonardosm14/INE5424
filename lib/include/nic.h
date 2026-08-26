/**
 * nic.h
 * INE5424
 *
 * NIC<Engine>: presents whatever transport Engine implements as an Ethernet
 * interface with a fixed buffer pool. Its own thread sleeps on the Engine's
 * arrival event, drains every pending frame and demultiplexes it by ethertype to
 * the protocol that attached for it, so nothing above ever blocks waiting for a
 * frame.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef NIC_H_
#define NIC_H_

#include <arpa/inet.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <thread>

#include "lib/include/buffer.h"
#include "lib/include/ethernet.h"
#include "lib/include/observer.h"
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
        // First statement of the destructor: the thread touches the pool and the
        // observer list, which stop existing as soon as this body returns.
        _running.store(false);
        if (_receive_thread.joinable()) {
            Engine::signal_event();
            _receive_thread.join();
        }
    }

    // Declared by the specification. The data path uses the buffer-oriented
    // family instead, which is what the Protocol's own comment prescribes and
    // what keeps a single buffer from end to end.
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

    // Declared by the specification, like send() above. They have no definition
    // on purpose: the data path is the buffer-oriented family, and a second
    // consumer of the socket would race the receive thread. A caller finds out
    // at link time, which is the answer to "why is nobody calling it?".
    int receive(Address *src, Protocol_Number *prot, void *data, unsigned int size);
    void address(Address address);

    Buffer *alloc(Address dst, Protocol_Number prot, unsigned int size) {
        if (size > Ethernet::MTU) {
            _statistics.tx_errors++;
            return nullptr;
        }
        Buffer *buf = allocate_buffer(0, Traits<NIC>::SEND_BUFFERS);
        if (buf == nullptr) {
            _statistics.tx_errors++;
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
            _statistics.tx_packets++;
            _statistics.tx_bytes += sent;
        } else {
            _statistics.tx_errors++;
        }
        return sent;
    }

    void free(Buffer *buf) {
        // One release per holder, and the slot comes back only on the last of
        // them. A fan-out gave the same buffer to several end-points, and each
        // of them releases it exactly once when it is done reading.
        if (buf->release() != 0) {
            return;
        }
        // Arrival is edge-triggered: with the receive half of the pool empty the
        // drain gave up with frames still queued in the socket, and if traffic
        // stops no further SIGIO would ever come to collect them. The flag is
        // one for the whole pool, so returning a send buffer wakes the drain
        // too - it finds the receive half still full and goes back to sleep.
        if (_pool_exhausted.exchange(false)) {
            Engine::signal_event();
        }
    }

    int unmarshal(Buffer *buf, Address *src, Address *dst, void *data, unsigned int size) {
        unsigned int payload_size = 0;
        if (buf->size() > sizeof(Ethernet::Header)) {
            payload_size = buf->size() - sizeof(Ethernet::Header);
        }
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

    using Observed::attach;
    using Observed::detach;

 protected:
    // Starting the receive thread is a step of its own, and the caller is the
    // facade, once the whole stack is built. Neither end of that is arbitrary:
    // the socket is bound before this constructor returns, so a thread that ran
    // earlier would drain with an empty observer list and throw away frames the
    // kernel had already queued; and a thread started from inside attach() would
    // be running while the constructor that called it - Protocol's, which the
    // specification writes that way - had not finished, and could dispatch on a
    // half-built object. Idempotent, so the facade can call it on every entry.
    void start() {
        std::call_once(_started, [this] {
            _receive_thread = std::thread(&NIC::receive_loop, this);
        });
    }

 private:
    // Traits names two halves and the pool honours them, because the two ends
    // fail differently: out of buffers the drain leaves the frame in the socket,
    // while a send that cannot allocate drops the reading for good.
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

    // The first drain is unconditional because arrival notification is
    // edge-triggered and the socket is bound before it is armed: whatever the
    // kernel queued in between raises no signal of its own.
    void receive_loop() {
        while (_running.load()) {
            drain();
            Engine::wait_event();
            if (!_running.load()) {
                return;
            }
        }
    }

    void drain() {
        for (;;) {
            Buffer *buf = allocate_buffer(Traits<NIC>::SEND_BUFFERS, BUFFER_SIZE);
            if (buf == nullptr) {
                _pool_exhausted.store(true);
                // a free() may have landed in between
                buf = allocate_buffer(Traits<NIC>::SEND_BUFFERS, BUFFER_SIZE);
                if (buf == nullptr) {
                    return;  // nothing was dropped: the frame is still in the socket
                }
                _pool_exhausted.store(false);
            }
            int received = Engine::receive(buf->frame(), sizeof(Ethernet::Frame));
            if (received <= 0) {
                if (received < 0) {
                    _statistics.rx_errors++;
                }
                free(buf);
                return;
            }
            buf->size(received);
            _statistics.rx_packets++;
            _statistics.rx_bytes += received;

            if (!Observed::notify(ntohs(buf->frame()->header.prot), buf)) {
                _statistics.rx_dropped++;
                free(buf);
            }
        }
    }

    Statistics _statistics;
    Buffer _buffer[BUFFER_SIZE];
    std::mutex _pool_mutex;
    std::atomic<bool> _pool_exhausted;
    std::atomic<bool> _running;
    std::once_flag _started;
    std::thread _receive_thread;
};

#endif  // NIC_H_
