/**
 * protocol.h
 * INE5424
 *
 * Protocol turns Ethernet addresses into logical ones. An address is
 * {vehicle MAC, component port}, which any vehicle can build for any other
 * without looking anything up. The communicators observe it by port.
 *
 * It is also where a frame's medium is decided, so no application ever chooses
 * between the bus and the socket. Every Protocol observes a local NIC, over
 * Shared_Engine, which is the bus the processes of one vehicle share. The
 * vehicle's gateway binds a second NIC to that same Protocol, a NIC<Engine>
 * over the raw socket to the other vehicles, the very interface the first stage
 * used; that single binding is what makes a process the gateway, and the
 * routing between the two media lives here, not in the application.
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
 * On the external interface the link-layer destination is always broadcast, so
 * the vehicle a frame is for travels in the header. A component's Protocol
 * delivers to its own end-points and drops what is not for us. The gateway's
 * Protocol carries the two media: a frame off the bus bound outside the vehicle
 * goes out the external interface, and a frame off it is put back on the bus
 * verbatim so every component receives it with its true origin. Keeping a frame
 * in is decided from the link-layer destination: this host's own MAC means the
 * frame stays inside.
 *
 * The observed list and the NIC pointers are static, as the specification
 * writes it for the NIC pointer and the observed. The send/receive/attach/detach
 * entry points the specification declares are static and have to reach them;
 * that is also why the constructor assigns them in the body where the
 * specification uses an initialiser list. Exactly one Protocol is built per
 * process, so these statics are its own, and the gateway binds its external NIC
 * to that one Protocol instead of standing up a second: a process has a single
 * stack, whether it bridges or not. The general unit test gives each of its
 * hosts a different engine type, which yields a different Protocol type with its
 * own statics.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef PROTOCOL_H_
#define PROTOCOL_H_

#include <arpa/inet.h>
#include <endian.h>

#include <cstring>

#include "lib/include/clock.h"
#include "lib/include/ethernet.h"
#include "lib/include/observer.h"
#include "lib/include/utils/traits.h"

// Handed PTP frames the moment they arrive, on the NIC receive thread, so the
// arrival instant is taken before any dispatch jitter. The gateway's PTP is the
// only implementation; a Protocol with none attached just drops PTP frames.
class PTP_Handler {
 public:
    virtual void on_ptp(const void *payload, unsigned int size, long long recv_raw_ns) = 0;

 protected:
    ~PTP_Handler() {
    }
};

template <typename NIC, typename External>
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
    // Reserved for the vehicle-to-vehicle PTP exchange. A frame on this port is
    // handled by the gateway's PTP and never surfaces to a Communicator.
    static const Port PORT_PTP = 0xFFFE;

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

    // The destination vehicle, both ports, the payload length and the origin
    // timestamp. Only the destination's MAC is here: the sender's already
    // travels as the Ethernet source. The length travels instead of being
    // derived from the frame size because a frame can carry more bytes than the
    // payload: real Ethernet pads anything under 60 bytes, and the padding is
    // indistinguishable from payload on the other side. The timestamp is the
    // synchronised time the sender stamped, in network order like the rest, so
    // M = {origin, timestamp, payload} rides in the header.
    class Header {
     public:
        Header() : _host(), _from(0), _to(0), _size(0), _timestamp{} {
        }
        Header(Physical_Address host, Port from, Port to, unsigned short size,
               long long timestamp = 0)
                : _host(host), _from(htons(from)), _to(htons(to)), _size(htons(size)) {
            unsigned long long network = htobe64(static_cast<unsigned long long>(timestamp));
            std::memcpy(_timestamp, &network, sizeof(_timestamp));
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
        long long timestamp() const {
            unsigned long long network;
            std::memcpy(&network, _timestamp, sizeof(network));
            return static_cast<long long>(be64toh(network));
        }

     private:
        Physical_Address _host;
        unsigned short _from;
        unsigned short _to;
        unsigned short _size;
        // A byte array, not a 64-bit integer, so the header needs no padding to
        // align it and no packed attribute, which the non-POD MAC above would
        // defeat anyway. It travels big-endian like the fields before it.
        unsigned char _timestamp[8];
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
    static_assert(sizeof(Header) == 20,
                  "protocol header is a MAC, three 16-bit fields and a 64-bit timestamp");
    static_assert(sizeof(Packet) == sizeof(Header) + MTU, "packet must be header plus data");

 protected:
    // Every process builds exactly one of these, over its local bus. A gateway
    // then binds an external NIC to it with bind_external(); nothing else does.
    Protocol(NIC *nic) {
        _nic = nic;
        _external = nullptr;
        _nic->attach(this, PROTO);
    }

 public:
    ~Protocol() {
        _nic->detach(this, PROTO);
        if (_external != nullptr) {
            _external->detach(this, PROTO);
        }
    }

    // Makes this process the gateway: the one Protocol it already has starts
    // carrying a second medium, the external interface to the other vehicles.
    // The routing between the two then lives in send() and update(); the caller
    // only owns the external NIC's lifetime.
    void bind_external(External *external) {
        _external = external;
        _external->attach(this, PROTO);
    }

    void unbind_external() {
        if (_external != nullptr) {
            _external->detach(this, PROTO);
            _external = nullptr;
        }
    }

    // The gateway's PTP registers here to receive the clock-sync frames arriving
    // on the reserved port. A null handler, which is every process but the
    // gateway, just drops them.
    static void attach_ptp(PTP_Handler *handler) {
        _ptp = handler;
    }

    static void detach_ptp() {
        _ptp = nullptr;
    }

    // Broadcasts a PTP frame on the reserved port, out the external interface
    // the gateway holds, since the exchange is between vehicles. Only the
    // gateway, the one Protocol with an external interface, ever calls it.
    static int send_ptp(const void *data, unsigned int size) {
        if (_external == nullptr || size > MTU) {
            return -1;
        }
        Buffer *buf = _external->alloc(Physical_Address::BROADCAST, PROTO, sizeof(Header) + size);
        if (buf == nullptr) {
            return -1;
        }
        Packet *packet = reinterpret_cast<Packet *>(buf->frame()->payload);
        *packet->header() = Header(Physical_Address::BROADCAST, PORT_PTP, PORT_PTP,
                                   static_cast<unsigned short>(size));
        std::memcpy(packet->template data<unsigned char>(), data, size);
        int sent = _external->send(buf);
        _external->free(buf);
        return sent > 0 ? static_cast<int>(size) : -1;
    }

    static int send(Address from, Address to, const void *data, unsigned int size) {
        // Checked here and not left to NIC::alloc: near 2^32, sizeof(Header) +
        // size wraps around to a small number that alloc would accept, and the
        // copy below would then run gigabytes past the buffer.
        if (size > MTU) {
            return -1;
        }
        // The synchronised time, stamped as late as possible so it names the
        // moment the frame really leaves. Clamped so a backward PTP correction
        // never stamps a frame earlier than one already sent by this process.
        long long stamp = Clock::monotonic(Clock::raw_now_ns() + _nic->clock_offset());
        bool inside = to.paddr() == _nic->address();
        Buffer *buf = _nic->alloc(inside ? _nic->address() : Physical_Address::BROADCAST, PROTO,
                                  sizeof(Header) + size);
        if (buf == nullptr) {
            return -1;
        }
        Packet *packet = reinterpret_cast<Packet *>(buf->frame()->payload);
        *packet->header() = Header(to.paddr(), from.port(), to.port(), size, stamp);
        std::memcpy(packet->template data<unsigned char>(), data, size);

        // The bus reaches the siblings, and a component's own gateway picks the
        // frame up there to carry it out. A gateway end-point short-cuts that
        // and puts an outward-bound frame on the external interface itself.
        int sent = _nic->send(buf);
        if (_external != nullptr && !inside) {
            _external->send(buf);
        }
        _nic->free(buf);
        return sent > 0 ? static_cast<int>(size) : -1;
    }

    static int receive(Buffer *buf, Address *from, long long *timestamp, void *data,
                       unsigned int size) {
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
        if (timestamp != nullptr) {
            *timestamp = packet.header()->timestamp();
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
    void update(typename NIC::Observed *obs, typename NIC::Protocol_Number, Buffer *buf) override {
        // The arrival instant, taken before any dispatch work, so the PTP
        // timestamp is not inflated by the branches below.
        long long recv_raw_ns = Clock::raw_now_ns();
        bool from_external =
                (_external != nullptr) && (obs == static_cast<typename External::Observed *>(_external));

        if (buf->size() < sizeof(Ethernet::Header) + sizeof(Header)) {
            if (from_external) {
                _external->free(buf);
            } else {
                _nic->free(buf);
            }
            return;
        }

        Packet *packet = reinterpret_cast<Packet *>(buf->frame()->payload);

        // A PTP frame: the clock-sync exchange between vehicles. Handed to the
        // gateway's PTP right here, synchronously, and never bridged onto the
        // bus nor delivered to any end-point. A process with no PTP attached
        // (every one but the gateway) just drops it.
        if (packet->header()->to() == PORT_PTP) {
            if (_ptp != nullptr) {
                _ptp->on_ptp(packet->template data<unsigned char>(), packet->header()->size(),
                             recv_raw_ns);
            }
            if (from_external) {
                _external->free(buf);
            } else {
                _nic->free(buf);
            }
            return;
        }

        // A frame from another vehicle. The gateway puts it back on the bus
        // exactly as it arrived, so every component receives it with its true
        // origin, then lets it go. The gateway keeps no end-points of its own.
        if (from_external) {
            _nic->send(buf);
            _external->free(buf);
            return;
        }

        // A frame off the bus, seen by the gateway: carry it out unless it is
        // for this vehicle. The link-layer destination the sender set is the
        // whole decision, so own MAC keeps the frame inside.
        if (_external != nullptr) {
            if (buf->frame()->header.dst != _nic->address()) {
                _external->send(buf);
            }
            _nic->free(buf);
            return;
        }

        // A frame off the bus, seen by a component: deliver it to this process's
        // end-points, dropping what is not for us.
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
    // The external interface, present only in the vehicle's gateway: a
    // NIC<Engine> over the raw socket. A null here is what tells a component's
    // Protocol apart from its gateway's.
    static External *_external;
    // The gateway's PTP, or null in every other process. Set it and PTP frames
    // on the reserved port are handed here instead of being dropped.
    static PTP_Handler *_ptp;
    // Channel protocols are usually singletons, and this one is: the library
    // builds one stack per process and hands it out.
    static Observed _observed;
};

template <typename NIC, typename External>
const typename NIC::Protocol_Number Protocol<NIC, External>::PROTO;

template <typename NIC, typename External>
NIC *Protocol<NIC, External>::_nic = nullptr;

template <typename NIC, typename External>
External *Protocol<NIC, External>::_external = nullptr;

template <typename NIC, typename External>
PTP_Handler *Protocol<NIC, External>::_ptp = nullptr;

template <typename NIC, typename External>
typename Protocol<NIC, External>::Observed Protocol<NIC, External>::_observed;

template <typename NIC, typename External>
const typename Protocol<NIC, External>::Address Protocol<NIC, External>::Address::BROADCAST(
        Ethernet::Address::BROADCAST, Protocol<NIC, External>::PORT_ANY);

#endif  // PROTOCOL_H_
