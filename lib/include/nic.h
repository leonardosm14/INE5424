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

#include <cstring>

#include "lib/include/buffer.h"
#include "lib/include/ethernet.h"
#include "lib/include/observer.h"
#include "lib/include/utils/statistics.h"

template <typename Engine>
class NIC : public Ethernet,
            public Conditionally_Data_Observed<Buffer<Ethernet::Frame>, Ethernet::Protocol>,
            private Engine {
 public:
    typedef Ethernet::Address Address;
    typedef Ethernet::Protocol Protocol_Number;
    typedef Conditional_Data_Observer<Buffer<Ethernet::Frame>, Ethernet::Protocol> Observer;
    typedef Conditionally_Data_Observed<Buffer<Ethernet::Frame>, Ethernet::Protocol> Observed;

    NIC() : _address(Engine::address()) {
        _instance = this;
        Engine::notify(&NIC::handle_receive);
    }

    ~NIC() {
        if (_instance == this) {
            _instance = nullptr;
        }
    }

    int send(Address dst, Protocol_Number prot, const void *data, unsigned int size) {
        Buffer<Ethernet::Frame> *buf = alloc(dst, prot, size);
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
        Buffer<Ethernet::Frame> *buf = new Buffer<Ethernet::Frame>();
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
        delete buf;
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

        if (src) {
            *src = buf->frame()->src;
        }
        if (dst) {
            *dst = buf->frame()->dst;
        }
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
    // Fired from Engine's SIGIO handler: drains every pending frame and
    // demuxes it to whoever attached for its protocol number.
    static void handle_receive() {
        if (!_instance) {
            return;
        }

        while (true) {
            Buffer<Ethernet::Frame> *buf = new Buffer<Ethernet::Frame>();
            int received = _instance->Engine::receive(buf->frame(), sizeof(Ethernet::Frame));
            if (received <= 0) {
                delete buf;
                break;
            }
            buf->size(received);
            _instance->_statistics.rx_packets++;
            _instance->_statistics.rx_bytes += received;

            Protocol_Number prot = ntohs(buf->frame()->prot);
            if (!_instance->notify(prot, buf)) {
                delete buf;
            }
        }
    }

    Address _address;
    Statistics _statistics;
    static NIC *_instance;
};

template <typename Engine>
NIC<Engine> *NIC<Engine>::_instance = nullptr;

#endif  // NIC_H_
