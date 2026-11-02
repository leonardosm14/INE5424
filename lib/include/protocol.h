/**
 * protocol.h
 * INE5424
 *
 * Protocol turns MACs into logical addresses {vehicle MAC, port} and decides
 * the medium of every frame. Every process runs it over the local bus NIC; an
 * end-point on PORT_RCU (the vehicle's gateway), PORT_RSU or PORT_CENTRAL also
 * brings up the raw socket NIC and the PTP that keeps the machine's clock.
 *
 *   {own MAC,   port}      one component of this vehicle, never on the wire
 *   {other MAC, port}      one component of another vehicle
 *   {BROADCAST, PORT_ANY}  everyone; any MAC/port mix narrows it the same way
 *
 * On the wire the destination is always broadcast. The gateway carries out
 * every bus frame not addressed to its own MAC and puts every wire frame back
 * on the bus unchanged. Frames carry the sender's position, and the gateway
 * drops wire frames from another quadrant: that is the collision domain.
 * The central RSU stamps no position, which every quadrant accepts.
 *
 * All state is static, as the specification has it: one Protocol per process.
 */

#ifndef PROTOCOL_H_
#define PROTOCOL_H_

#include <arpa/inet.h>
#include <endian.h>

#include <cstring>

#include "lib/include/ethernet.h"
#include "lib/include/observer.h"
#include "lib/include/position.h"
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
    static const Port PORT_ANY = 0xFFFF;
    static const Port PORT_PTP = 0xFFFE;
    static const Port PORT_RCU = 0xFFFD;
    static const Port PORT_RSU = 0xFFFC;
    static const Port PORT_CENTRAL = 0xFFFB;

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
            return _paddr != Physical_Address() || _port != PORT_NONE;
        }
        bool operator==(const Address &a) const {
            return _paddr == a._paddr && _port == a._port;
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

    // Destination MAC, ports, payload length (Ethernet pads short frames),
    // sender position and timestamp, all in network order. The sender's MAC is
    // the Ethernet source.
    class Header {
     public:
        Header() : Header(Physical_Address(), 0, 0, 0) {
        }
        Header(Physical_Address host, Port from, Port to, unsigned short size,
               long long timestamp = 0, Position position = Position())
                : _host(host),
                  _from(htons(from)),
                  _to(htons(to)),
                  _size(htons(size)),
                  _x(htons(static_cast<unsigned short>(position.x()))),
                  _y(htons(static_cast<unsigned short>(position.y()))) {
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
        Position position() const {
            return Position(static_cast<short>(ntohs(_x)), static_cast<short>(ntohs(_y)));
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
        unsigned short _x;
        unsigned short _y;
        unsigned char _timestamp[8];  // bytes, so the header needs no padding
    };

    static const unsigned int MTU = NIC::MTU - sizeof(Header);
    typedef unsigned char Data[MTU];

    class Packet : public Header {
     public:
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

    static_assert(sizeof(Header) == 24, "a MAC, five 16-bit fields and a 64-bit timestamp");
    static_assert(sizeof(Packet) == sizeof(Header) + MTU, "a packet is its header and data");

 protected:
    explicit Protocol(NIC *nic) {
        _nic = nic;
        _self = this;
        _nic->attach(this, PROTO);
    }

 public:
    // The raw socket goes only with the stack: its buffers may still sit in
    // an end-point's queue.
    ~Protocol() {
        if (_external != nullptr) {
            _external->stop();
            _external->detach(this, PROTO);
            delete _external;
            _external = nullptr;
        }
        _nic->detach(this, PROTO);
    }

    static long long now() {
        return _nic->clock_now();
    }
    static long long kernel_time() {
        return _nic->kernel_time();
    }
    static void adjust_clock(long long delta) {
        _nic->adjust_clock(delta);
    }
    static void synchronized() {
        _nic->synchronized();
    }
    static const Physical_Address &address() {
        return _nic->address();
    }
    static Position position() {
        return _nic->position();
    }

    static int send(Address from, Address to, const void *data, unsigned int size) {
        if (size > MTU || to.port() == PORT_PTP) {
            return -1;
        }
        bool inside = to.paddr() == _nic->address();
        Physical_Address link = inside ? _nic->address() : Physical_Address::BROADCAST;
        Buffer *buf = _nic->alloc(link, PROTO, sizeof(Header) + size);
        if (buf == nullptr) {
            return -1;
        }
        Packet *packet = reinterpret_cast<Packet *>(buf->frame()->payload);
        *packet->header() = Header(to.paddr(), from.port(), to.port(), size, now(), position());
        std::memcpy(packet->template data<unsigned char>(), data, size);

        int sent = _nic->send(buf);
        // The gateway never hears its own frames on the bus, so it sends them out itself.
        _media.p();
        if (_external != nullptr && !inside) {
            _external->send(buf);
        }
        _media.v();
        _nic->free(buf);
        return sent > 0 ? static_cast<int>(size) : -1;
    }

    // Only the PTP calls it, and the PTP exists only with the raw socket.
    static int send_ptp(const void *data, unsigned int size, Position position) {
        Buffer *buf = _external->alloc(Physical_Address::BROADCAST, PROTO, sizeof(Header) + size);
        if (buf == nullptr) {
            return -1;
        }
        Packet *packet = reinterpret_cast<Packet *>(buf->frame()->payload);
        *packet->header() = Header(Physical_Address::BROADCAST, PORT_PTP, PORT_PTP, size, now(),
                                   position);
        std::memcpy(packet->template data<unsigned char>(), data, size);
        int sent = _external->send(buf);
        _external->free(buf);
        return sent > 0 ? static_cast<int>(size) : -1;
    }

    static int receive(Buffer *buf, Address *from, long long *timestamp, Position *position,
                       void *data, unsigned int size) {
        Packet packet;
        Physical_Address src;
        int length = _nic->unmarshal(buf, &src, nullptr, &packet, sizeof(Header) + size);
        release(buf);

        // A header claiming more than arrived is cut to what did.
        unsigned int payload = packet.header()->size();
        if (payload > length - sizeof(Header)) {
            payload = length - sizeof(Header);
        }
        std::memcpy(data, packet.template data<unsigned char>(), payload);
        *from = Address(src, packet.header()->from());
        if (timestamp != nullptr) {
            *timestamp = packet.header()->timestamp();
        }
        if (position != nullptr) {
            *position = packet.header()->position();
        }
        return payload;
    }

    // Nobody talks before the machine's clock is synchronised. The gateway's
    // end-point is what starts the PTP, so it brings it up before waiting.
    static void attach(Observer *obs, Address address) {
        if (speaks_for_machine(address.port())) {
            bring_up(address.port());
        }
        _nic->wait_synchronized();
        _observed.attach(obs, address.port());
    }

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
        _media.p();
        _external = external;
        _central = role == PTP::MASTER;
        _ptp = new PTP(role);
        _media.v();
        external->start();
    }

    static void stop_ptp() {
        _media.p();
        PTP *ptp = _ptp;
        _ptp = nullptr;
        _media.v();
        delete ptp;
    }

    static bool from_wire(typename NIC::Observed *obs) {
        _media.p();
        bool wire = _external != nullptr &&
                    obs == static_cast<typename External::Observed *>(_external);
        _media.v();
        return wire;
    }

    // Same quadrant, or no position at all (the central RSU). The central RSU
    // itself only hears the latter.
    static bool in_range(const Position &sender) {
        if (!sender.on_grid()) {
            return sender == Position();
        }
        _media.p();
        bool central = _central;
        _media.v();
        return !central && sender.quadrant() == position().quadrant();
    }

    // Back to the pool it came from.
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
        bool wire = from_wire(obs);
        Position sender = packet->header()->position();
        if (wire && !in_range(sender)) {
            release(buf);
            return;
        }

        if (packet->header()->to() == PORT_PTP) {
            long long arrival = kernel_time();
            typename PTP::Frame frame;
            std::memcpy(&frame, packet->template data<unsigned char>(), sizeof(frame));
            _media.p();
            if (_ptp != nullptr) {
                _ptp->on_ptp(buf->frame()->header.src, sender, frame, arrival);
            }
            _media.v();
            release(buf);
            return;
        }

        _media.p();
        if (wire) {
            _nic->send(buf);
        } else if (_external != nullptr && buf->frame()->header.dst != _nic->address()) {
            _external->send(buf);
        }
        _media.v();

        const Physical_Address &host = packet->header()->host();
        if (host != Physical_Address::BROADCAST && host != _nic->address()) {
            release(buf);
            return;
        }
        Port to = packet->header()->to();
        bool taken = to == PORT_ANY ? _observed.notify_all(to, buf) : _observed.notify(to, buf);
        if (!taken) {
            release(buf);
        }
    }

    static NIC *_nic;
    static Protocol *_self;
    // Only with an end-point on a machine port; guarded by _media.
    static External *_external;
    static PTP *_ptp;
    static bool _central;
    static Semaphore _media;
    static Observed _observed;
};

template <typename NIC, typename External>
const typename NIC::Protocol_Number Protocol<NIC, External>::PROTO;

template <typename NIC, typename External>
NIC *Protocol<NIC, External>::_nic = nullptr;

template <typename NIC, typename External>
Protocol<NIC, External> *Protocol<NIC, External>::_self = nullptr;

template <typename NIC, typename External>
External *Protocol<NIC, External>::_external = nullptr;

template <typename NIC, typename External>
typename Protocol<NIC, External>::PTP *Protocol<NIC, External>::_ptp = nullptr;

template <typename NIC, typename External>
bool Protocol<NIC, External>::_central = false;

template <typename NIC, typename External>
Semaphore Protocol<NIC, External>::_media{1};

template <typename NIC, typename External>
typename Protocol<NIC, External>::Observed Protocol<NIC, External>::_observed;

template <typename NIC, typename External>
const typename Protocol<NIC, External>::Address Protocol<NIC, External>::Address::BROADCAST(
        Ethernet::Address::BROADCAST, Protocol<NIC, External>::PORT_ANY);

#endif  // PROTOCOL_H_
