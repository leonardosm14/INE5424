/**
 * nic.h
 * INE5424
 *
 * NIC<Engine>: unifies whatever transport Engine implements behind the Ethernet-framed API
 * described by the project's Communication spec. Reception is asynchronous:
 * Engine fires handle_receive() from its SIGIO handler as soon as the kernel
 * has a frame ready, and frames are demuxed to observers immediately, with
 * no blocking rendezvous.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef NIC_H_
#define NIC_H_

#include <arpa/inet.h>
#include <pthread.h>

#include <cstring>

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
    typedef Conditional_Data_Observer<Buffer<Ethernet::Frame>, Ethernet::Protocol> Observer;
    typedef Conditionally_Data_Observed<Buffer<Ethernet::Frame>, Ethernet::Protocol> Observed;

 protected:
    NIC() : _address(Engine::address()) {
        pthread_mutex_init(&_buffer_mutex, nullptr);
        _instance = this;
        Engine::notify(&NIC::handle_receive);
    }

 public:
    ~NIC() {
        if (_instance == this) {
            _instance = nullptr;
        }
        pthread_mutex_destroy(&_buffer_mutex);
    }

    int send(Address dst, Protocol_Number prot, const void *data, unsigned int size) {
        Buffer<Ethernet::Frame> *buf = alloc(dst, prot, size);
        if (!buf) {
            return -1;  // pool exhausted
        }
        std::memcpy(buf->frame()->payload, data, size);

        int sent = send(buf);
        free(buf);
        return sent;
    }

    int receive(Address *src, Protocol_Number *prot, void *data, unsigned int size) {
        Buffer<Ethernet::Frame> buf;
        int received = Engine::receive(buf.frame(), sizeof(Ethernet::Frame));
        if (received < 0) {
            return received;
        }
        buf.size(received);

        Address dst;
        int payload_size = unmarshal(&buf, src, &dst, data, size);
        if (prot) {
            *prot = ntohs(buf.frame()->prot);
        }
        if (payload_size > 0) {
            _statistics.rx_packets++;
            _statistics.rx_bytes += payload_size;
        }
        return payload_size;
    }

    Buffer<Ethernet::Frame> *alloc(Address dst, Protocol_Number prot, unsigned int size) {
        Buffer<Ethernet::Frame> *buf = allocate_buffer();
        if (!buf) {
            return nullptr;
        }
        buf->frame()->dst = dst;
        buf->frame()->src = _address;
        buf->frame()->prot = htons(prot);
        buf->size(sizeof(Ethernet::Header) + size);
        return buf;
    }

    int send(Buffer<Ethernet::Frame> *buf) {
        int sent = Engine::send(buf->frame(), buf->size());
        if (sent > 0) {
            _statistics.tx_packets++;
            _statistics.tx_bytes += sent;
        }
        return sent;
    }

    void free(Buffer<Ethernet::Frame> *buf) {
        pthread_mutex_lock(&_buffer_mutex);
        _buffer_used[buf - _buffer] = false;
        pthread_mutex_unlock(&_buffer_mutex);
    }

    int unmarshal(Buffer<Ethernet::Frame> *buf, Address *src, Address *dst, void *data,
                  unsigned int size) {
        unsigned int payload_size = 0;
        if (buf->size() > sizeof(Ethernet::Header)) {
            payload_size = buf->size() - sizeof(Ethernet::Header);
        }

        unsigned int copy_size = size;
        if (payload_size < size) {
            copy_size = payload_size;
        }

        if (src)
            *src = buf->frame()->src;

        if (dst)
            *dst = buf->frame()->dst;

        std::memcpy(data, buf->frame()->payload, copy_size);

        return copy_size;
    }

    const Address &address() const {
        return _address;
    }
    void address(Address address) {
        _address = address;
    }

    const Statistics &statistics() const {
        return _statistics;
    }

    using Observed::attach;
    using Observed::detach;

 private:
    // Draws a free slot from the fixed pool (shared by tx and rx paths, both
    // of which can run concurrently: the caller's thread and Engine's own
    // notification thread), or nullptr if the pool is exhausted.
    Buffer<Ethernet::Frame> *allocate_buffer() {
        pthread_mutex_lock(&_buffer_mutex);
        Buffer<Ethernet::Frame> *buf = nullptr;
        for (unsigned int i = 0; i < BUFFER_SIZE; ++i) {
            if (!_buffer_used[i]) {
                _buffer_used[i] = true;
                buf = &_buffer[i];
                break;
            }
        }
        pthread_mutex_unlock(&_buffer_mutex);
        return buf;
    }

    // Fired from Engine's SIGIO handler: drains every pending frame and
    // demuxes it to whoever attached for its protocol number.
    static void handle_receive() {
        if (!_instance) {
            return;
        }

        while (true) {
            Buffer<Ethernet::Frame> *buf = _instance->allocate_buffer();
            if (!buf) {
                break;  // pool exhausted; drop until a slot frees up
            }
            int received = _instance->Engine::receive(buf->frame(), sizeof(Ethernet::Frame));
            if (received <= 0) {
                _instance->free(buf);
                break;
            }
            buf->size(received);
            unsigned int payload_size = 0;
            if (received > static_cast<int>(sizeof(Ethernet::Header))) {
                payload_size = received - sizeof(Ethernet::Header);
            }
            _instance->_statistics.rx_packets++;
            _instance->_statistics.rx_bytes += payload_size;

            Protocol_Number prot = ntohs(buf->frame()->prot);
            if (!_instance->notify(prot, buf)) {
                _instance->free(buf);
            }
        }
    }

    Address _address;
    Statistics _statistics;
    Buffer<Ethernet::Frame> _buffer[BUFFER_SIZE];
    bool _buffer_used[BUFFER_SIZE] = {};
    pthread_mutex_t _buffer_mutex;
    static NIC *_instance;
};

template <typename Engine>
NIC<Engine> *NIC<Engine>::_instance = nullptr;

#endif  // NIC_H_
