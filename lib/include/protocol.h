/**
 * protocol.h
 * INE5424
 *
 * Protocol<NIC>: the layer that turns Ethernet addresses into logical ones. An
 * address is {MAC of the vehicle, port of the component}, which every vehicle
 * can form for every other without asking anyone. It observes the NIC by
 * ethertype and is itself observed by the communicators, by port.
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
    // Logical broadcast: a message addressed here reaches every communicator,
    // whatever port it registered for.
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
        // const, and his signature otherwise. Without it the operator is not
        // viable for a const operand, resolution falls back on the conversion
        // to bool - which is const - and two different addresses compare equal
        // with no warning at all. Measured: `const Address a(...,7), b(...,9);
        // a == b` gives true. The const is the only change to his line.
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

    // Ports of both ends plus the payload length. The length is carried and not
    // deduced from the frame size because real Ethernet hardware pads every
    // frame up to 60 bytes, and the padding is indistinguishable from payload.
    class Header {
     public:
        Header() : _from(0), _to(0), _size(0) {
        }
        Header(Port from, Port to, unsigned short size)
                : _from(htons(from)), _to(htons(to)), _size(htons(size)) {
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

    // What send() and update() rely on when they lay a Packet over the frame's
    // payload: header first, data right after it, nothing in between.
    static_assert(sizeof(Header) == 6, "protocol header is three 16-bit fields");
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
        if (size > MTU) {
            return -1;
        }
        Buffer *buf = _nic->alloc(to.paddr(), PROTO, sizeof(Header) + size);
        if (buf == nullptr) {
            return -1;
        }
        Packet *packet = reinterpret_cast<Packet *>(buf->frame()->payload);
        *packet->header() = Header(from.port(), to.port(), size);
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

        if (unmarshalled < static_cast<int>(sizeof(Header))) {
            return -1;
        }
        unsigned int available = unmarshalled - sizeof(Header);
        unsigned int payload = packet.header()->size();
        if (payload > available) {
            payload = available;
        }
        std::memcpy(data, packet.template data<unsigned char>(), payload);
        if (from != nullptr) {
            *from = Address(src, packet.header()->from());
        }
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
        Port to = packet->header()->to();

        // Whoever accepts the buffer releases it, and one nobody accepts comes
        // straight back to the pool - the line below is his, and it still says
        // exactly that. It holds with any number of end-points: the reference
        // the pool took is handed to the first taker, deliver() counts the ones
        // that match and adds the rest before waking anybody, and the last to
        // release is the one that returns the slot. Counting afterwards would
        // let a quick reader free it while the others had not been told yet.
        if (!((to == PORT_ANY) ? _observed.notify_all(to, buf) : _observed.notify(to, buf))) {
            _nic->free(buf);
        }
    }

    static NIC *_nic;
    // Channel protocols are usually singletons, and this one is: the library
    // builds a single stack per process and hands it out.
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
