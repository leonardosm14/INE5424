/**
 * protocol.h
 * INE5424
 *
 * Protocol turns Ethernet addresses into logical ones. An address is
 * {vehicle MAC, component port}, which any vehicle can build for any other
 * without looking anything up. The communicators observe it by port.
 *
 * It is also where a frame's medium is decided, so no application ever chooses
 * between the bus and the socket. Every process builds the same stack: one
 * Protocol over a local NIC, on Shared_Engine, the bus the processes of one
 * vehicle share. Three ports are reserved for the agents that speak for a whole
 * machine on the network: PORT_RCU, the vehicle's gateway, PORT_RSU, the
 * roadside unit of a quadrant, and PORT_CENTRAL, the one all of those take
 * their time from. An end-point attached on any of them brings up a second NIC
 * on this same Protocol, a NIC<Engine> over the raw socket, and the PTP that
 * keeps the machine's clock; the central RSU's PTP is the master. That address
 * is the only thing
 * that makes a process the gateway, and the routing between the two media
 * lives here, in send() and update().
 *
 * What an address reaches:
 *
 *   {own MAC,   port}      one component of this vehicle, never on the wire
 *   {own MAC,   PORT_ANY}  every component of this vehicle, never on the wire
 *   {other MAC, port}      one component of another vehicle
 *   {other MAC, PORT_ANY}  every component of another vehicle
 *   {BROADCAST, port}      that role on every vehicle, this one included
 *   {BROADCAST, PORT_ANY}  everyone
 *
 * On the external interface the link-layer destination is always broadcast, so
 * the vehicle a frame is for travels in the header. Off the bus, the gateway
 * carries out every frame not addressed to its own MAC; off the wire, it puts
 * every frame back on the bus verbatim, so each component receives it with its
 * true origin and timestamp. Every process, the gateway included, then delivers
 * to its own end-points what is addressed to them.
 *
 * Frames on PORT_PTP are the clock exchange between machines. They are handed
 * to the PTP and never reach a Communicator.
 *
 * Every frame carries the quadrant its sender was in, which is how the domains
 * of collision are modelled: on the wire everything is still broadcast, and the
 * gateway drops what comes off it from another quadrant, before it reaches the
 * bus. A vehicle therefore only hears, and is only heard by, the machines in its
 * own quadrant, the RSU of that quadrant included. There is one RSU per
 * quadrant, fixed, and each is the PTP master of its own: a vehicle takes its
 * time from the RSU of the quadrant it is in. Those RSUs are themselves slaves
 * of one more, the central RSU, which is in no quadrant: what it sends and what
 * is sent to it is stamped QUAD_ANY, which no quadrant filters out. So the
 * fleet has one time, and a vehicle that drives into another quadrant finds the
 * clock it already keeps.
 *
 * The observed list, the NIC pointers and the PTP are static, as the
 * specification writes it for the NIC pointer and the observed: the
 * send/receive/attach/detach entry points it declares are static and have to
 * reach them. Exactly one Protocol is built per process, so these statics are
 * its own. The unit tests give each of their hosts a different engine type,
 * which yields a different Protocol type with its own statics.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef PROTOCOL_H_
#define PROTOCOL_H_

#include <arpa/inet.h>
#include <endian.h>

#include <cstring>

#include "lib/include/ethernet.h"
#include "lib/include/observer.h"
#include "lib/include/ptp.h"
#include "lib/include/utils/semaphore.h"
#include "lib/include/utils/traits.h"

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
    // Reserved for the PTP exchange between machines. A frame on this port is
    // handled by the PTP and never surfaces to a Communicator.
    static const Port PORT_PTP = 0xFFFE;
    // The agent that speaks for a vehicle on the network, its gateway.
    static const Port PORT_RCU = 0xFFFD;
    // The roadside unit, the fixed point every vehicle takes its time from.
    static const Port PORT_RSU = 0xFFFC;
    // The central RSU, the one every RSU takes its time from.
    static const Port PORT_CENTRAL = 0xFFFB;
    // The quadrant of a frame that belongs to none, so none drops it. Only the
    // clock exchange between the RSUs carries it; the GPS answers 1 to 4.
    static const short QUAD_ANY = 0;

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

    // The destination vehicle, both ports, the payload length, the origin
    // timestamp and the quadrant the sender was in. Only the destination's MAC
    // is here: the sender's already travels as the Ethernet source. The length
    // travels instead of being derived from the frame size because a frame can
    // carry more bytes than the
    // payload: real Ethernet pads anything under 60 bytes, and the padding is
    // indistinguishable from payload on the other side. The timestamp is the
    // synchronised time the sender stamped, in network order like the rest, so
    // M = {origin, timestamp, payload} rides in the header.
    class Header {
     public:
        Header() : _host(), _from(0), _to(0), _size(0), _quad(0), _timestamp{} {
        }
        Header(Physical_Address host, Port from, Port to, unsigned short size,
               long long timestamp = 0, short quad = 0)
                : _host(host),
                  _from(htons(from)),
                  _to(htons(to)),
                  _size(htons(size)),
                  _quad(htons(static_cast<unsigned short>(quad))) {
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
        short quad() const {
            return static_cast<short>(ntohs(_quad));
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
        unsigned short _quad;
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
    static_assert(sizeof(Header) == 22,
                  "protocol header is a MAC, four 16-bit fields and a 64-bit timestamp");
    static_assert(sizeof(Packet) == sizeof(Header) + MTU, "packet must be header plus data");

 protected:
    Protocol(NIC *nic) {
        _nic = nic;
        _self = this;
        _nic->attach(this, PROTO);
    }

 public:
    // The wire outlives the end-point that brought it up: a buffer from its
    // pool may still sit in an end-point's queue after that end-point left, and
    // it is only safe to delete once the whole stack is going away.
    ~Protocol() {
        if (_external != nullptr) {
            _external->stop();
            _external->detach(this, PROTO);
            delete _external;
        }
        _nic->detach(this, PROTO);
    }

    // The vehicle's synchronised time, from the clock driver, through the bus
    // NIC so the unit tests can stand a clock of their own in for it.
    static long long now() {
        return _nic->clock_now();
    }

    static void adjust_clock(long long delta) {
        _nic->adjust_clock(delta);
    }

    // Lets the agents of this machine through to talk; the PTP calls it once.
    static void synchronized() {
        _nic->synchronized();
    }

    static const Physical_Address &address() {
        return _nic->address();
    }

    // The quadrant this machine is in right now, from the GPS driver.
    static short quadrant() {
        return _nic->quadrant();
    }

    // The kernel's time, before any correction: the PTP measures with it.
    static long long kernel_time() {
        return _nic->kernel_time();
    }

    // Out the external interface, on the reserved port. Only the PTP calls it,
    // and the PTP only ever exists once the external interface does. The
    // quadrant is the PTP's to say, since it is the one that knows whom it is
    // talking to.
    static int send_ptp(const void *data, unsigned int size, short quad) {
        Buffer *buf = _external->alloc(Physical_Address::BROADCAST, PROTO, sizeof(Header) + size);
        if (buf == nullptr) {
            return -1;
        }
        Packet *packet = reinterpret_cast<Packet *>(buf->frame()->payload);
        *packet->header() = Header(Physical_Address::BROADCAST, PORT_PTP, PORT_PTP,
                                   static_cast<unsigned short>(size), now(), quad);
        std::memcpy(packet->template data<unsigned char>(), data, size);
        int sent = _external->send(buf);
        _external->free(buf);
        return sent > 0 ? static_cast<int>(size) : -1;
    }

    static int send(Address from, Address to, const void *data, unsigned int size) {
        // Checked here and not left to NIC::alloc: near 2^32, sizeof(Header) +
        // size wraps around to a small number that alloc would accept, and the
        // copy below would then run gigabytes past the buffer.
        // The reserved port is the PTP's: a frame on it would be taken for a
        // clock exchange by every machine that hears it.
        if (size > MTU || to.port() == PORT_PTP) {
            return -1;
        }
        bool inside = to.paddr() == _nic->address();
        Buffer *buf = _nic->alloc(inside ? _nic->address() : Physical_Address::BROADCAST, PROTO,
                                  sizeof(Header) + size);
        if (buf == nullptr) {
            return -1;
        }
        Packet *packet = reinterpret_cast<Packet *>(buf->frame()->payload);
        // Stamped as late as possible, so it names the moment the frame leaves.
        // The driver never hands out the same time twice nor goes back, so no
        // two frames of one agent, nor of one machine, carry the same time.
        *packet->header() = Header(to.paddr(), from.port(), to.port(), size, now(), quadrant());
        std::memcpy(packet->template data<unsigned char>(), data, size);

        // The bus reaches the siblings, and the vehicle's gateway picks the
        // frame up there to carry it out. The gateway never hears its own frames
        // on the bus, so an outward-bound one of its own goes out from here.
        int sent = _nic->send(buf);
        _media.p();
        if (_external != nullptr && !inside) {
            _external->send(buf);
        }
        _media.v();
        _nic->free(buf);
        return sent > 0 ? static_cast<int>(size) : -1;
    }

    static int receive(Buffer *buf, Address *from, long long *timestamp, short *quad, void *data,
                       unsigned int size) {
        Packet packet;
        Physical_Address src;
        int unmarshalled = _nic->unmarshal(buf, &src, nullptr, &packet, sizeof(Header) + size);
        release(buf);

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
        if (quad != nullptr) {
            *quad = packet.header()->quad();
        }
        return payload;
    }

    // Nobody talks before the machine's clock is synchronised, so an end-point
    // is only handed back once it is. The gateway's own end-point is what
    // starts that synchronisation, so it brings the wire and the PTP up first.
    // The end-point is attached only after the wait: attached before, it would
    // be handed frames its application cannot read yet, since the application
    // is still in the constructor, and in the gateway those would hold the
    // wire's buffers until no PTP reply could come in any more.
    static void attach(Observer *obs, Address address) {
        if (speaks_for_machine(address.port())) {
            bring_up(address.port());
        }
        _nic->wait_synchronized();
        _observed.attach(obs, address.port());
    }

    // The gateway's end-point leaving stops the PTP; the wire stays until the
    // stack goes (see ~Protocol). Communicator::stop() detaches and its
    // destructor detaches again, so the PTP may already be gone here.
    static void detach(Observer *obs, Address address) {
        _observed.detach(obs, address.port());
        if (speaks_for_machine(address.port())) {
            stop_ptp();
        }
    }

 private:
    typedef ::PTP<Protocol> PTP;

    static bool speaks_for_machine(Port port) {
        return port == PORT_RCU || port == PORT_RSU || port == PORT_CENTRAL;
    }

    static void bring_up(Port port) {
        typename PTP::Role role = PTP::SLAVE;
        if (port == PORT_RSU) {
            role = PTP::RELAY;
        } else if (port == PORT_CENTRAL) {
            role = PTP::MASTER;
        }
        External *external = new External;
        external->attach(_self, PROTO);
        // The wire before the PTP, since a slave starts asking from its
        // constructor, and both before the receive thread, which drains whatever
        // already waits in the socket and has to tell it came from the wire.
        _media.p();
        _external = external;
        _central = (role == PTP::MASTER);
        _ptp = new PTP(role);
        _media.v();
        external->start();
    }

    static bool arrived_on_wire(typename NIC::Observed *obs) {
        _media.p();
        bool wire = (_external != nullptr) &&
                    (obs == static_cast<typename External::Observed *>(_external));
        _media.v();
        return wire;
    }

    // The central RSU is in no quadrant, so it hears only what is stamped for
    // none.
    static bool in_range(short quad) {
        if (quad == QUAD_ANY) {
            return true;
        }
        _media.p();
        bool central = _central;
        _media.v();
        return !central && quad == quadrant();
    }

    // Taken out of update()'s reach first, then deleted, which joins the
    // slave's thread while the wire it sends on is still there.
    static void stop_ptp() {
        _media.p();
        PTP *ptp = _ptp;
        _ptp = nullptr;
        _media.v();
        delete ptp;
    }

    // A buffer goes back to the NIC whose pool it came from. Frames off the wire
    // reach the gateway's own end-points too, so they come back through here.
    static void release(Buffer *buf) {
        _media.p();
        bool external = _external != nullptr && _external->owns(buf);
        _media.v();
        if (external) {
            _external->free(buf);
        } else {
            _nic->free(buf);
        }
    }

    void update(typename NIC::Observed *obs, typename NIC::Protocol_Number, Buffer *buf) override {
        if (buf->size() < sizeof(Ethernet::Header) + sizeof(Header)) {
            release(buf);
            return;
        }

        Packet *packet = reinterpret_cast<Packet *>(buf->frame()->payload);

        // The domain of collision: the wire carries every quadrant's frames and
        // a machine only hears its own. What comes off it stamped with another
        // quadrant goes no further than here, so no component of the vehicle
        // sees it. The bus is the vehicle's own, in one quadrant, and is not
        // filtered.
        bool from_wire = arrived_on_wire(obs);
        if (from_wire && !in_range(packet->header()->quad())) {
            release(buf);
            return;
        }

        // The arrival is read before anything that may wait, so it is the time
        // the frame got here and not the time this thread got the lock.
        if (packet->header()->to() == PORT_PTP) {
            long long arrival = kernel_time();
            typename PTP::Frame frame;
            std::memcpy(&frame, packet->template data<unsigned char>(), sizeof(frame));
            _media.p();
            if (_ptp != nullptr) {
                _ptp->on_ptp(buf->frame()->header.src, packet->header()->quad(), frame, arrival);
            }
            _media.v();
            release(buf);
            return;
        }

        // Between the two media. Off the wire, everything goes back on the bus
        // verbatim; off the bus, what is not for this vehicle goes out. The
        // link-layer destination the sender set is the whole decision, so own
        // MAC keeps the frame inside. Locked, since an end-point may bring the
        // wire up while the bus is already delivering.
        _media.p();
        if (from_wire) {
            _nic->send(buf);
        } else if (_external != nullptr && buf->frame()->header.dst != _nic->address()) {
            _external->send(buf);
        }
        _media.v();

        // Then to this process's own end-points, dropping what is not for us.
        const Physical_Address &host = packet->header()->host();
        if (host != Physical_Address::BROADCAST && host != _nic->address()) {
            release(buf);
            return;
        }
        Port to = packet->header()->to();

        // Whoever takes the buffer releases it, and one nobody takes goes
        // straight back to the pool. Holds for any number of end-points, because
        // deliver() counts them before waking anybody.
        if (!((to == PORT_ANY) ? _observed.notify_all(to, buf) : _observed.notify(to, buf))) {
            release(buf);
        }
    }

    static NIC *_nic;
    static Protocol *_self;
    // The external interface and the PTP, present only in a process whose
    // end-point holds PORT_RCU or PORT_RSU. A null here is what tells every
    // other process's Protocol apart from the gateway's. Guarded by _media,
    // since an end-point brings them up, and the PTP down, while the bus is
    // already delivering.
    static External *_external;
    static PTP *_ptp;
    static bool _central;
    static Semaphore _media;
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
Protocol<NIC, External> *Protocol<NIC, External>::_self = nullptr;

template <typename NIC, typename External>
typename Protocol<NIC, External>::PTP *Protocol<NIC, External>::_ptp = nullptr;

template <typename NIC, typename External>
Semaphore Protocol<NIC, External>::_media{1};

template <typename NIC, typename External>
bool Protocol<NIC, External>::_central = false;

template <typename NIC, typename External>
typename Protocol<NIC, External>::Observed Protocol<NIC, External>::_observed;

template <typename NIC, typename External>
const typename Protocol<NIC, External>::Address Protocol<NIC, External>::Address::BROADCAST(
        Ethernet::Address::BROADCAST, Protocol<NIC, External>::PORT_ANY);

#endif  // PROTOCOL_H_
