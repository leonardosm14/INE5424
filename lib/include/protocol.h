/**
 * protocol.h
 * INE5424
 *
 * Protocol<NIC> turns Ethernet addresses into logical ones. An address is
 * {vehicle MAC, component port}, which any vehicle can build for any other
 * without looking anything up. It observes the NIC by ethertype, and the
 * communicators observe it by port.
 *
 * What an address reaches, decided in send() and update():
 *
 *   {own MAC,   port}      one component of this vehicle, never on the wire
 *   {own MAC,   PORT_ANY}  every component of this vehicle, never on the wire
 *   {other MAC, port}      one component of another vehicle
 *   {other MAC, PORT_ANY}  every component of another vehicle
 *   {BROADCAST, port}      that role on every vehicle, this one included
 *   {BROADCAST, PORT_ANY}  everyone
 *
 * On the wire the link-layer destination is always broadcast, so the vehicle a
 * frame is for travels in the header, and update() drops what is not for us.
 * Keeping a frame off the wire is the gateway's call, made from the link-layer
 * destination: this host's own MAC means the frame stays in the vehicle.
 *
 * The observed list is static, as the specification writes it. The NIC pointer
 * was made static to match, because the send/receive/attach/detach entry points
 * the specification declares are static and have to reach it; that is also why
 * the constructor assigns it in the body where the specification uses an
 * initialiser list. Two protocols of the same type in one process therefore
 * share both. The general unit test gets around that by giving each of its
 * hosts a different engine type, which yields a different Protocol type with
 * its own statics.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef PROTOCOL_H_
#define PROTOCOL_H_

#include <arpa/inet.h>

#include <cstring>

#include "lib/include/ethernet.h"
#include "lib/include/observer.h"
#include "lib/include/utils/traits.h"

template <typename NIC>
class Protocol : private NIC::Observer {
 public:
    static const typename NIC::Protocol_Number PROTO =
            Traits<Protocol>::ETHERNET_PROTOCOL_NUMBER;

    typedef typename NIC::Buffer Buffer;
    typedef typename NIC::Address Physical_Address;
    typedef unsigned short Port;

    static const Port PORT_NONE = 0;
    // Logical broadcast: reaches every communicator, whatever port it took.
    static const Port PORT_ANY = 0xFFFF;

    typedef Concurrent_Observer<Buffer, Port> Observer;
    typedef Concurrent_Observed<Buffer, Port> Observed;

    class Address {
     public:
        enum Null { NULL_ADDRESS = 0 };

        Address() : _paddr(), _port(PORT_NONE) {
        }
        Address(const Null &) : _paddr(), _port(PORT_NONE) {
        }
        Address(Physical_Address paddr, Port port) : _paddr(paddr), _port(port) {
        }

        operator bool() const {
            return (_paddr != Physical_Address() || _port != PORT_NONE);
        }
        // The specification's signature plus const. Without const this is not
        // viable for a const operand, overload resolution falls back on the
        // conversion to bool, and two different addresses compare equal with no
        // warning at all.
        bool operator==(Address a) const {
            return (_paddr == a._paddr) && (_port == a._port);
        }

        const Physical_Address &paddr() const {
            return _paddr;
        }
        Port port() const {
            return _port;
        }

        static const Address BROADCAST;

     private:
        Physical_Address _paddr;
        Port _port;
    };

    // The destination vehicle, both ports and the payload length. Only the
    // destination's MAC is here: the sender's already travels as the Ethernet
    // source. The length travels instead of being derived from the frame size
    // because a frame can carry more bytes than the payload: real Ethernet pads
    // anything under 60 bytes, and the padding is indistinguishable from
    // payload on the other side.
    class Header {
     public:
        Header() : _host(), _from(0), _to(0), _size(0) {
        }
        Header(Physical_Address host, Port from, Port to, unsigned short size)
                : _host(host), _from(htons(from)), _to(htons(to)), _size(htons(size)) {
        }

        const Physical_Address &host() const {
            return _host;
        }
        Port from() const {
            return ntohs(_from);
        }
        Port to() const {
            return ntohs(_to);
        }
        unsigned short size() const {
            return ntohs(_size);
        }

     private:
        Physical_Address _host;
        unsigned short _from;
        unsigned short _to;
        unsigned short _size;
    };

    static const unsigned int MTU = NIC::MTU - sizeof(Header);
    typedef unsigned char Data[MTU];

    class Packet : public Header {
     public:
        Packet() {
        }

        Header *header() {
            return this;
        }

        template <typename T>
        T *data() {
            return reinterpret_cast<T *>(&_data);
        }

     private:
        Data _data;
    } __attribute__((packed));

    // send() and update() lay a Packet straight over the frame payload, so the
    // header has to come first with the data right behind it.
    static_assert(sizeof(Header) == 12, "protocol header is a MAC and three 16-bit fields");
    static_assert(sizeof(Packet) == sizeof(Header) + MTU, "packet must be header plus data");

 protected:
    Protocol(NIC *nic) {
        _nic = nic;
        _nic->attach(this, PROTO);
    }

 public:
    ~Protocol() {
        _nic->detach(this, PROTO);
    }

    static int send(Address from, Address to, const void *data, unsigned int size) {
        // Checked here and not left to NIC::alloc: near 2^32, sizeof(Header) +
        // size wraps around to a small number that alloc would accept, and the
        // copy below would then run gigabytes past the buffer.
        if (size > MTU) {
            return -1;
        }
        bool inside = to.paddr() == _nic->address();
        Buffer *buf = _nic->alloc(inside ? _nic->address() : Physical_Address::BROADCAST, PROTO,
                                  sizeof(Header) + size);
        if (buf == nullptr) {
            return -1;
        }
        Packet *packet = reinterpret_cast<Packet *>(buf->frame()->payload);
        *packet->header() = Header(to.paddr(), from.port(), to.port(), size);
        std::memcpy(packet->template data<unsigned char>(), data, size);

        int sent = _nic->send(buf);
        _nic->free(buf);
        return sent > 0 ? static_cast<int>(size) : -1;
    }

    static int receive(Buffer *buf, Address *from, void *data, unsigned int size) {
        Packet packet;
        Physical_Address src;
        int unmarshalled = _nic->unmarshal(buf, &src, nullptr, &packet, sizeof(Header) + size);
        _nic->free(buf);

        // update() only lets through frames holding both headers, so a header
        // is always here. One claiming more payload than arrived is a truncated
        // frame or a peer that is not one of ours: take what is really there
        // instead of reading past the buffer.
        unsigned int available = unmarshalled - sizeof(Header);
        unsigned int payload = packet.header()->size();
        if (payload > available) {
            payload = available;
        }
        std::memcpy(data, packet.template data<unsigned char>(), payload);
        *from = Address(src, packet.header()->from());
        return payload;
    }

    static void attach(Observer *obs, Address address) {
        _observed.attach(obs, address.port());
    }

    static void detach(Observer *obs, Address address) {
        _observed.detach(obs, address.port());
    }

 private:
    void update(typename NIC::Observed *, typename NIC::Protocol_Number, Buffer *buf) override {
        if (buf->size() < sizeof(Ethernet::Header) + sizeof(Header)) {
            _nic->free(buf);
            return;
        }
        Packet *packet = reinterpret_cast<Packet *>(buf->frame()->payload);
        const Physical_Address &host = packet->header()->host();
        if (host != Physical_Address::BROADCAST && host != _nic->address()) {
            _nic->free(buf);
            return;
        }
        Port to = packet->header()->to();

        // Whoever takes the buffer releases it, and one nobody takes goes
        // straight back to the pool. Holds for any number of end-points, because
        // deliver() counts them before waking anybody.
        if (!((to == PORT_ANY) ? _observed.notify_all(to, buf) : _observed.notify(to, buf))) {
            _nic->free(buf);
        }
    }

    static NIC *_nic;
    // Channel protocols are usually singletons, and this one is: the library
    // builds one stack per process and hands it out.
    static Observed _observed;
};

template <typename NIC>
const typename NIC::Protocol_Number Protocol<NIC>::PROTO;

template <typename NIC>
NIC *Protocol<NIC>::_nic = nullptr;

template <typename NIC>
typename Protocol<NIC>::Observed Protocol<NIC>::_observed;

template <typename NIC>
const typename Protocol<NIC>::Address Protocol<NIC>::Address::BROADCAST(
        Ethernet::Address::BROADCAST, Protocol<NIC>::PORT_ANY);

#endif  // PROTOCOL_H_
