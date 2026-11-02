/**
 * nic.h
 * INE5424
 *
 * NIC<Engine>: an Ethernet interface with a fixed buffer pool over whatever
 * transport the Engine is. Its receive thread sleeps on the Engine's arrival
 * event, drains every pending frame and notifies the protocol of its ethertype.
 */

#ifndef NIC_H_
#define NIC_H_

#include <arpa/inet.h>

#include <cstring>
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
    template <typename, typename>
    friend class ::Protocol;

 public:
    static const unsigned int BUFFER_SIZE =
            Traits<NIC>::SEND_BUFFERS + Traits<NIC>::RECEIVE_BUFFERS;

    typedef Ethernet::Address Address;
    typedef Ethernet::Protocol Protocol_Number;
    typedef ::Buffer<Ethernet::Frame> Buffer;
    typedef Conditional_Data_Observer<Buffer, Ethernet::Protocol> Observer;
    typedef Conditionally_Data_Observed<Buffer, Ethernet::Protocol> Observed;

 protected:
    NIC() {
    }

 public:
    ~NIC() {
        stop();
    }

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

    Buffer *alloc(Address dst, Protocol_Number prot, unsigned int size) {
        Buffer *buf = nullptr;
        if (size <= Ethernet::MTU) {
            buf = take(0, Traits<NIC>::SEND_BUFFERS);
        }
        if (buf == nullptr) {
            _statistics.sent(-1);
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
        _statistics.sent(sent);
        return sent;
    }

    void free(Buffer *buf) {
        if (buf->release() != 0) {
            return;
        }
        // The drain gave up for lack of buffers; wake it now that one is back.
        _mutex.p();
        bool exhausted = _exhausted;
        _exhausted = false;
        _mutex.v();
        if (exhausted) {
            Engine::signal_event();
        }
    }

    int unmarshal(Buffer *buf, Address *src, Address *dst, void *data, unsigned int size) {
        unsigned int length = buf->size() - sizeof(Ethernet::Header);
        if (length < size) {
            size = length;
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

    // What the machine's processes share, which only the local bus NIC knows.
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

    bool owns(const Buffer *buf) const {
        return buf >= _buffer && buf < _buffer + BUFFER_SIZE;
    }

    using Observed::attach;
    using Observed::detach;

 protected:
    // Only once the whole stack exists, or frames get drained with nobody to
    // notify.
    void start() {
        _mutex.p();
        if (!_receiver.joinable()) {
            _receiver = std::thread(&NIC::receive_loop, this);
        }
        _mutex.v();
    }

    void stop() {
        _mutex.p();
        _running = false;
        _mutex.v();
        if (_receiver.joinable()) {
            Engine::signal_event();
            _receiver.join();
        }
    }

 private:
    Buffer *take(unsigned int first, unsigned int last) {
        for (unsigned int i = first; i < last; ++i) {
            if (_buffer[i].take()) {
                return &_buffer[i];
            }
        }
        return nullptr;
    }

    bool running() {
        _mutex.p();
        bool running = _running;
        _mutex.v();
        return running;
    }

    void receive_loop() {
        while (running()) {
            drain();
            Engine::wait_event();
        }
    }

    void drain() {
        for (;;) {
            Buffer *buf = take(Traits<NIC>::SEND_BUFFERS, BUFFER_SIZE);
            if (buf == nullptr) {
                _mutex.p();
                _exhausted = true;
                // A free() may have come in between; if not, the frame waits
                // in the Engine.
                buf = take(Traits<NIC>::SEND_BUFFERS, BUFFER_SIZE);
                if (buf != nullptr) {
                    _exhausted = false;
                }
                _mutex.v();
                if (buf == nullptr) {
                    return;
                }
            }
            int received = Engine::receive(buf->frame(), sizeof(Ethernet::Frame));
            if (received <= 0) {
                if (received < 0) {
                    _statistics.received(-1);
                }
                free(buf);
                return;
            }
            buf->size(received);
            _statistics.received(received);
            if (!Observed::notify(ntohs(buf->frame()->header.prot), buf)) {
                _statistics.dropped();
                free(buf);
            }
        }
    }

    Statistics _statistics;
    Buffer _buffer[BUFFER_SIZE];
    Semaphore _mutex{1};
    bool _running = true;
    bool _exhausted = false;
    std::thread _receiver;
};

#endif  // NIC_H_
