/**
 * protocol.h
 * INE5424
 */

#ifndef PROTOCOL_H_
#define PROTOCOL_H_

#include <arpa/inet.h>
#include <endian.h>

#include <cstdint>
#include <cstring>

#include "lib/include/clock.h"
#include "lib/include/ethernet.h"
#include "lib/include/gps.h"
#include "lib/include/message.h"
#include "lib/include/observer.h"
#include "lib/include/position.h"
#include "lib/include/ptp.h"
#include "lib/include/secret.h"
#include "lib/include/utils/semaphore.h"
#include "lib/include/utils/traits.h"

template <typename NIC, typename External>
class Protocol : private NIC::Observer {
 public:
    static const typename NIC::Protocol_Number PROTO = Traits<Protocol>::ETHERNET_PROTOCOL_NUMBER;

    typedef typename NIC::Buffer Buffer;
    typedef typename NIC::Address Physical_Address;
    typedef std::uint32_t Port;

    static const Port PORT_NONE = 0;
    static const Port PORT_ANY = 0xFFFFFFFF;
    static const Port PORT_PTP = 0xFFFFFFFE;

    typedef typename Traits<Protocol>::Clock Clock;
    typedef typename Traits<Protocol>::GPS GPS;
    typedef typename Traits<Protocol>::Secret Secret;
    typedef unsigned long long Key;

    // What this process is to the machine.
    enum Station { COMPONENT, GATEWAY, RSU, CENTRAL };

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
    // sender position and timestamp, and the tag, all in network order. The
    // sender's MAC is the Ethernet source.
    class Header {
     public:
        Header() : Header(Physical_Address(), 0, 0, 0) {
        }
        Header(Physical_Address host, Port from, Port to, unsigned short size,
               long long timestamp = 0, Position position = Position())
                : _host(host),
                  _size(htons(size)),
                  _x(htons(static_cast<unsigned short>(position.x()))),
                  _y(htons(static_cast<unsigned short>(position.y()))),
                  _tag{} {
            from = htonl(from);
            to = htonl(to);
            std::memcpy(_from, &from, sizeof(_from));
            std::memcpy(_to, &to, sizeof(_to));
            unsigned long long network = htobe64(static_cast<unsigned long long>(timestamp));
            std::memcpy(_timestamp, &network, sizeof(_timestamp));
        }

        const Physical_Address &host() const {
            return _host;
        }
        Port from() const {
            return port(_from);
        }
        Port to() const {
            return port(_to);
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

        // The MAC; 0 on PTP frames.
        Key tag() const {
            Key network;
            std::memcpy(&network, _tag, sizeof(network));
            return be64toh(network);
        }
        void tag(Key tag) {
            Key network = htobe64(tag);
            std::memcpy(_tag, &network, sizeof(_tag));
        }

     private:
        static Port port(const unsigned char *bytes) {
            Port port;
            std::memcpy(&port, bytes, sizeof(port));
            return ntohl(port);
        }

        // The 32-bit fields are kept as bytes, so the header needs no padding.
        Physical_Address _host;
        unsigned char _from[4];
        unsigned char _to[4];
        unsigned short _size;
        unsigned short _x;
        unsigned short _y;
        unsigned char _timestamp[8];
        unsigned char _tag[8];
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

    static_assert(sizeof(Header) == 36,
                  "a MAC, two ports, three 16-bit fields, a timestamp and a tag");
    static_assert(sizeof(Packet) == sizeof(Header) + MTU, "a packet is its header and data");

 protected:
    explicit Protocol(NIC *nic) {
        _nic = nic;
        _self = this;
        _nic->attach(this, PROTO);
    }

 public:
    // The raw socket goes only with the stack: its buffers may still sit in
    // an end-point's queue. Its receive thread stops first, since it calls the
    // PTP, and the PTP goes before the socket it sends on.
    ~Protocol() {
        if (_external != nullptr) {
            _external->stop();
            delete _ptp;
            _external->detach(this, PROTO);
            delete _external;
        }
        _nic->detach(this, PROTO);
        // Static: the unit tests build a second stack of the same type.
        _external = nullptr;
        _ptp = nullptr;
        _central = false;
        _ready = 0;
        _needed = CLOCK;
        _opened = false;
        _rejected_lock.p();
        _rejected = 0;
        _rejected_lock.v();
    }

    // Once per process, before any end-point. Returns only when the clock is
    // synchronised, the quadrant's key is known and the GPS answers.
    static void init(Station station) {
        if (station != COMPONENT) {
            typename PTP::Role role = PTP::SLAVE;
            if (station == RSU) {
                role = PTP::RELAY;
            } else if (station == CENTRAL) {
                role = PTP::MASTER;
            }
            _external = new External;
            _external->attach(_self, PROTO);
            _central = station == CENTRAL;
            // The central RSU only keeps time and needs no key.
            if (station != CENTRAL) {
                _gate.p();
                _needed = CLOCK | KEY;
                _gate.v();
            }
            _ptp = new PTP(role);
            _external->start();
        }
        _nic->start();
        _nic->wait_synchronized();
        // Space: the first reading loads the GPS driver, so a machine without
        // one stops here, at boot, and not on its first send.
        GPS::position();
    }

    // The PTP calls both: the gate opens once the clock is set and the key known.
    static void synchronized() {
        open(CLOCK);
    }
    static void keyed(Key key) {
        _nic->key(key);
        open(KEY);
    }
    static const Physical_Address &address() {
        return _nic->address();
    }

    // The quadrant's key, shared by every process of the vehicle: it changes
    // when the vehicle joins another quadrant.
    static Key key() {
        return _nic->key();
    }

    // Frames dropped because their MAC did not check out.
    static unsigned int rejected() {
        _rejected_lock.p();
        unsigned int rejected = _rejected;
        _rejected_lock.v();
        return rejected;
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
        *packet->header() =
                Header(to.paddr(), from.port(), to.port(), size, Clock::now(), GPS::position());
        std::memcpy(packet->template data<unsigned char>(), data, size);
        sign(buf);

        int sent = _nic->send(buf);
        // The gateway never hears its own frames on the bus, so it sends them out itself.
        if (_external != nullptr && !inside) {
            _external->send(buf);
        }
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
        *packet->header() = Header(Physical_Address::BROADCAST, PORT_PTP, PORT_PTP, size,
                                   Clock::now(), position);
        std::memcpy(packet->template data<unsigned char>(), data, size);
        int sent = _external->send(buf);
        _external->free(buf);
        return sent > 0 ? static_cast<int>(size) : -1;
    }

    // XOR of the sender's MAC, the untagged header and the data, folded into
    // 8 bytes, XORed with the key.
    static Key tag(const Physical_Address &src, const Header &header, const void *data, Key key) {
        Header untagged = header;
        untagged.tag(0);
        unsigned char sum[sizeof(Key)] = {};
        unsigned int i = 0;
        auto fold = [&](const void *bytes, unsigned int size) {
            for (unsigned int k = 0; k < size; ++k, ++i) {
                sum[i % sizeof(Key)] ^= static_cast<const unsigned char *>(bytes)[k];
            }
        };
        fold(src.bytes(), Ethernet::ADDRESS_SIZE);
        fold(&untagged, sizeof(untagged));
        fold(data, header.size());
        Key folded;
        std::memcpy(&folded, sum, sizeof(folded));
        return folded ^ key;
    }

    // size is what arrived after the header.
    static bool authentic(const Physical_Address &src, Packet *packet, unsigned int size,
                          Key key) {
        const Header *header = packet->header();
        return header->size() <= size &&
               header->tag() == tag(src, *header, packet->template data<unsigned char>(), key);
    }

    // Unpacks the frame into the message and gives the buffer back.
    static void receive(Buffer *buf, Message *message) {
        Packet packet;
        Physical_Address src;
        int length =
                _nic->unmarshal(buf, &src, nullptr, &packet, sizeof(Header) + Message::MAX_SIZE);
        release(buf);

        const Header *header = packet.header();
        unsigned int payload = header->size();
        if (payload > length - sizeof(Header)) {
            payload = length - sizeof(Header);
        }
        message->data(packet.template data<unsigned char>(), payload);
        message->origin(src, header->from(), header->position());
        message->destination(header->host(), header->to());
        message->timestamp(header->timestamp());
    }

    static void attach(Observer *obs, Address address) {
        _observed.attach(obs, address.port());
    }

    static void detach(Observer *obs, Address address) {
        _observed.detach(obs, address.port());
    }

 private:
    typedef ::PTP<Protocol> PTP;

    enum Part : unsigned int { CLOCK = 1, KEY = 2 };

    static void open(Part part) {
        _gate.p();
        _ready |= part;
        bool open = !_opened && (_ready & _needed) == _needed;
        if (open) {
            _opened = true;
        }
        _gate.v();
        if (open) {
            _nic->synchronized();
        }
    }

    static void sign(Buffer *buf) {
        Packet *packet = reinterpret_cast<Packet *>(buf->frame()->payload);
        packet->header()->tag(tag(buf->frame()->header.src, *packet->header(),
                                  packet->template data<unsigned char>(), _nic->key()));
    }

    static bool from_wire(typename NIC::Observed *obs) {
        return _external != nullptr && obs == static_cast<typename External::Observed *>(_external);
    }

    // Same quadrant, or no position at all (the central RSU). The central RSU
    // itself only hears the latter.
    static bool in_range(const Position &sender) {
        if (!sender.on_grid()) {
            return sender == Position();
        }
        return !_central && sender.quadrant() == GPS::position().quadrant();
    }

    // Back to the pool it came from.
    static void release(Buffer *buf) {
        if (_external != nullptr && _external->owns(buf)) {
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
            long long arrival = Clock::kernel();
            typename PTP::Frame frame;
            std::memcpy(&frame, packet->template data<unsigned char>(), sizeof(frame));
            // Only the raw socket brings PTP frames, and it never comes without a PTP.
            _ptp->on_ptp(buf->frame()->header.src, sender, frame, arrival);
            release(buf);
            return;
        }

        unsigned int size = buf->size() - sizeof(Ethernet::Header) - sizeof(Header);
        if (!authentic(buf->frame()->header.src, packet, size, _nic->key())) {
            _rejected_lock.p();
            ++_rejected;
            _rejected_lock.v();
            release(buf);
            return;
        }

        // Off the wire, onto the bus only what is for this vehicle; off the
        // bus, out to the wire what is not only for it.
        const Physical_Address &host = packet->header()->host();
        bool for_here = host == Physical_Address::BROADCAST || host == _nic->address();
        if (wire) {
            if (for_here) {
                _nic->send(buf);
            }
        } else if (_external != nullptr && buf->frame()->header.dst != _nic->address()) {
            _external->send(buf);
        }
        if (!for_here) {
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
    // Set by init() before any receive thread starts, so they need no lock.
    static External *_external;
    static PTP *_ptp;
    static bool _central;
    static Observed _observed;
    // Set by the PTP from its threads.
    static Semaphore _gate;
    static unsigned int _ready;
    static unsigned int _needed;
    static bool _opened;
    // Counted by the receiving thread, read by the application's.
    static Semaphore _rejected_lock;
    static unsigned int _rejected;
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
typename Protocol<NIC, External>::Observed Protocol<NIC, External>::_observed;

template <typename NIC, typename External>
Semaphore Protocol<NIC, External>::_gate{1};

template <typename NIC, typename External>
unsigned int Protocol<NIC, External>::_ready = 0;

template <typename NIC, typename External>
unsigned int Protocol<NIC, External>::_needed = Protocol<NIC, External>::CLOCK;

template <typename NIC, typename External>
bool Protocol<NIC, External>::_opened = false;

template <typename NIC, typename External>
Semaphore Protocol<NIC, External>::_rejected_lock{1};

template <typename NIC, typename External>
unsigned int Protocol<NIC, External>::_rejected = 0;

template <typename NIC, typename External>
const typename Protocol<NIC, External>::Address Protocol<NIC, External>::Address::BROADCAST(
        Ethernet::Address::BROADCAST, Protocol<NIC, External>::PORT_ANY);

#endif  // PROTOCOL_H_
