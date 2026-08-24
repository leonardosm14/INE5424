/**
 * unit-tests.cpp
 * INE5424 - P1 (Stage 1)
 *
 * The part of the library that can be checked without a network: wire layouts,
 * byte order, addressing and both Observer x Observed pairs. Everything that
 * needs a raw socket is covered by the fleet test instead.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#include <arpa/inet.h>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>

#include "lib/include/so2.h"
#include "lib/include/utils/list.h"

namespace {

unsigned int failures = 0;

const unsigned short PORT_A = 1;
const unsigned short PORT_B = 3;

void check(bool condition, const char *what) {
    if (!condition) {
        std::printf("FAIL %s\n", what);
        ++failures;
    }
}

void ethernet_layout() {
    check(sizeof(Ethernet::Header) == 14, "ethernet header is 14 bytes on the wire");
    check(sizeof(Ethernet::Frame) == 14 + Ethernet::MTU, "frame is header plus payload");

    for (unsigned int i = 0; i < Ethernet::ADDRESS_SIZE; ++i) {
        check(Ethernet::Address::BROADCAST.bytes()[i] == 0xFF, "broadcast address is all ones");
    }
    check(Ethernet::Address() != Ethernet::Address::BROADCAST, "addresses compare by value");
}

void protocol_addressing() {
    check(!Address(), "a default address is null");
    check(!Address(Address::NULL_ADDRESS), "the null address is null");
    check(Address(Ethernet::Address::BROADCAST, PORT_B), "an address with a port is not null");
    check(Address(Ethernet::Address::BROADCAST, PORT_B) ==
                  Address(Ethernet::Address::BROADCAST, PORT_B),
          "addresses compare by both halves");
    check(!(Address(Ethernet::Address::BROADCAST, PORT_B) ==
            Address(Ethernet::Address::BROADCAST, PORT_A)),
          "a different port is a different address");
    check(Address::BROADCAST.port() == Channel::PORT_ANY,
          "the broadcast address reaches every port");
}

void protocol_header_is_network_order() {
    Channel::Header header(0x0102, 0x0304, 0x0506);
    check(header.from() == 0x0102 && header.to() == 0x0304 && header.size() == 0x0506,
          "header fields survive the round trip");

    unsigned char wire[sizeof(Channel::Header)];
    std::memcpy(wire, &header, sizeof(wire));
    const unsigned char expected[] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
    check(std::memcmp(wire, expected, sizeof(wire)) == 0, "header goes out in network order");
    check(sizeof(Channel::Packet) == sizeof(Channel::Header) + Channel::MTU,
          "a packet is its header followed by its data");
}

void message_clamps_to_its_capacity() {
    unsigned char oversized[Message::MAX_SIZE * 2];
    std::memset(oversized, 0xAB, sizeof(oversized));

    Message message(oversized, sizeof(oversized));
    check(message.size() == Message::MAX_SIZE, "a message never grows past its capacity");
    check(static_cast<const unsigned char *>(message.data())[0] == 0xAB, "the payload is kept");

    Message empty;
    check(empty.size() == 0, "a fresh message is empty");
}

void ordered_list_selects_by_condition() {
    Ordered_List<int, unsigned short, 4> list;
    int first = 1;
    int second = 2;

    check(list.insert(&first, 10), "the list accepts an entry");
    check(list.insert(&second, 20), "the list accepts a second entry");

    unsigned int matches = 0;
    for (auto entry = list.begin(); entry != list.end(); ++entry) {
        if (entry->rank() == 20) {
            check(entry->object() == &second, "the entry carries its own object");
            ++matches;
        }
    }
    check(matches == 1, "only the entry with the matching condition is found");

    list.remove(&second, 20);
    matches = 0;
    for (auto entry = list.begin(); entry != list.end(); ++entry) {
        ++matches;
    }
    check(matches == 1, "a removed entry is gone and the others stay");
}

void list_is_a_bounded_queue() {
    List<int, 3> list;
    int value[3] = {1, 2, 3};

    check(list.remove() == nullptr, "an empty queue hands out nothing");
    check(list.insert(&value[0]) && list.insert(&value[1]), "the queue accepts items");
    check(!list.insert(&value[2]), "a full queue refuses instead of overwriting");
    check(list.remove() == &value[0], "items come out in the order they went in");
    check(list.remove() == &value[1], "items come out in the order they went in");
    check(list.remove() == nullptr, "the queue is empty again");
}

// The destructor is protected on purpose: the observed half is always a base
// class, never an object on its own.
class Conditional_Observed : public Conditionally_Data_Observed<int, unsigned short> {};

class Counting_Observer : public Conditional_Data_Observer<int, unsigned short> {
 public:
    void update(Conditionally_Data_Observed<int, unsigned short> *, unsigned short,
                int *data) override {
        ++updates;
        last = data;
    }

    unsigned int updates = 0;
    int *last = nullptr;
};

void conditional_observer_notifies_only_its_condition() {
    Conditional_Observed observed;
    Counting_Observer observer;
    int data = 7;

    check(!observed.notify(1, &data), "a notification nobody wants is reported as unclaimed");

    observed.attach(&observer, 1);
    check(observed.notify(1, &data), "the matching observer is notified");
    check(observer.updates == 1 && observer.last == &data, "the data comes with the notification");
    check(!observed.notify(2, &data), "another condition does not reach this observer");

    observed.detach(&observer, 1);
    check(!observed.notify(1, &data), "a detached observer is no longer notified");
}

class Queueing_Observer : public Concurrent_Observer<int, unsigned short> {};

void concurrent_observer_queues_and_releases() {
    Concurrent_Observed<int, unsigned short> observed;
    Queueing_Observer sensor;
    Queueing_Observer ecu;
    int first = 1;
    int second = 2;

    observed.attach(&sensor, PORT_A);
    observed.attach(&ecu, PORT_B);

    check(observed.notify(PORT_B, &first), "a port addresses the observer that owns it");
    check(ecu.updated() == &first, "the observer is released with the data");

    check(observed.notify_all(Channel::PORT_ANY, &second),
          "the logical broadcast reaches every observer");
    check(sensor.updated() == &second && ecu.updated() == &second,
          "and each of them is released with the data");

    sensor.stop();
    check(sensor.updated() == nullptr, "stop releases the reader with no data");
}

// A transport that goes nowhere, so the real NIC can be exercised without a
// socket. It is also what makes the compiler check NIC::send(Address, ...): the
// specification declares that member, the data path does not use it, and a
// member of a class template that nobody calls is never instantiated.
class Idle_Engine {
 protected:
    Idle_Engine() : _address(0x02, 0x00, 0x00, 0x00, 0x00, 0x0A) {
    }
    ~Idle_Engine() {
    }

    int send(const void *, unsigned int size) {
        return static_cast<int>(size);
    }
    int receive(void *, unsigned int) {
        return -1;
    }
    const Ethernet::Address &address() const {
        return _address;
    }
    void wait_event() {
        _idle.p();
    }
    void signal_event() {
        _idle.v();
    }

 private:
    Ethernet::Address _address;
    Semaphore _idle;
};

// The constructor of NIC is protected on purpose, so specialising it is the only
// way to get one - which is exactly what the library's own facade does.
class Idle_NIC : public NIC<Idle_Engine> {};

// A transport that hands over two frames and then reports an empty socket, so
// the receive side of the real NIC runs without one: the thread that start()
// creates, the drain it does, the demultiplexing by ethertype - including the
// frame it has to reject - and the join the destructor waits for. Nothing else
// in this file reaches them. The rejected frame comes first, so by the time the
// observer is woken the drop has already been counted.
class Two_Frame_Engine {
 protected:
    Two_Frame_Engine() : _address(0x02, 0x00, 0x00, 0x00, 0x00, 0x0B), _delivered(0) {
    }
    ~Two_Frame_Engine() {
    }

    static const unsigned short FOREIGN_PROTOCOL = 0x88B6;

    int send(const void *, unsigned int size) {
        return static_cast<int>(size);
    }

    int receive(void *frame, unsigned int size) {
        unsigned int order = _delivered++;
        if (size < sizeof(Ethernet::Frame) || order > 1) {
            return -1;
        }
        Ethernet::Frame *arriving = static_cast<Ethernet::Frame *>(frame);
        arriving->header.dst = Ethernet::Address::BROADCAST;
        arriving->header.src = Ethernet::Address(0x02, 0x00, 0x00, 0x00, 0x00, 0x0C);
        arriving->header.prot = htons(order == 0 ? FOREIGN_PROTOCOL : Channel::PROTO);
        return static_cast<int>(sizeof(Ethernet::Header));
    }

    const Ethernet::Address &address() const {
        return _address;
    }
    void wait_event() {
        _event.p();
    }
    void signal_event() {
        _event.v();
    }

 private:
    Ethernet::Address _address;
    std::atomic<unsigned int> _delivered;
    Semaphore _event;
};

class Arrival_NIC : public NIC<Two_Frame_Engine> {
 public:
    using NIC::start;
};

// The protocol's place in the chain: it is notified from the receive thread and
// hands the buffer to whoever is waiting.
class Arrival_Observer : public Conditional_Data_Observer<Buffer<Ethernet::Frame>,
                                                          Ethernet::Protocol> {
 public:
    void update(Conditionally_Data_Observed<Buffer<Ethernet::Frame>, Ethernet::Protocol> *,
                Ethernet::Protocol, Buffer<Ethernet::Frame> *buf) override {
        std::lock_guard<std::mutex> lock(_mutex);
        _arrived = buf;
        _ready.notify_one();
    }

    // Bounded, so a receive path that stopped working fails the build instead of
    // hanging it. Nothing here depends on the bound being generous.
    Buffer<Ethernet::Frame> *awaited() {
        std::unique_lock<std::mutex> lock(_mutex);
        _ready.wait_for(lock, std::chrono::seconds(5), [this] { return _arrived != nullptr; });
        return _arrived;
    }

 private:
    std::mutex _mutex;
    std::condition_variable _ready;
    Buffer<Ethernet::Frame> *_arrived = nullptr;
};

void the_receive_thread_delivers_what_was_already_queued() {
    Arrival_Observer observer;
    Arrival_NIC nic;

    nic.attach(&observer, Channel::PROTO);
    nic.start();
    nic.start();  // idempotent: the facade calls it on every entry

    Buffer<Ethernet::Frame> *arrived = observer.awaited();
    check(arrived != nullptr, "the first drain collects what was queued before any notification");
    if (arrived != nullptr) {
        check(arrived->frame()->header.prot == htons(Channel::PROTO),
              "and the frame is demultiplexed to the observer of its ethertype");
        check(arrived->size() == sizeof(Ethernet::Header), "with the length it arrived with");
        nic.free(arrived);
    }
    check(nic.statistics().rx_packets.load() == 2 &&
                  nic.statistics().rx_bytes.load() == 2 * sizeof(Ethernet::Header),
          "the NIC counted both frames in");
    check(nic.statistics().rx_dropped.load() == 1,
          "and counted the one whose ethertype nobody had attached for");

    nic.detach(&observer, Channel::PROTO);
    // Leaving this scope destroys the NIC, which stops the thread and joins it.
}

void the_nic_counts_what_it_sends_and_what_it_refuses() {
    Idle_NIC nic;
    const char reading[] = "42";

    check(nic.send(Ethernet::Address::BROADCAST, Channel::PROTO, reading, sizeof(reading)) > 0,
          "the address-oriented send hands the frame to the transport");
    check(nic.statistics().tx_packets.load() == 1 &&
                  nic.statistics().tx_bytes.load() ==
                          sizeof(Ethernet::Header) + sizeof(reading),
          "and the counters the specification puts inside the NIC record it");

    check(nic.send(Ethernet::Address::BROADCAST, Channel::PROTO, reading, Ethernet::MTU + 1) < 0,
          "a payload past the MTU is refused instead of truncated");
    check(nic.statistics().tx_errors.load() == 1, "and the refusal is counted too");
}

// A stand-in for the NIC with the same surface the protocol uses, so the whole
// stack above the transport can be exercised without a socket: the frame the
// protocol lays down is inspected here, and fed back in as if it had arrived.
class Test_NIC : public Ethernet,
                 public Conditionally_Data_Observed<Buffer<Ethernet::Frame>, Ethernet::Protocol> {
 public:
    static const unsigned int BUFFER_SIZE = 4;

    typedef Ethernet::Address Address;
    typedef Ethernet::Protocol Protocol_Number;
    typedef ::Buffer<Ethernet::Frame> Buffer;
    typedef Conditional_Data_Observer<Buffer, Ethernet::Protocol> Observer;
    typedef Conditionally_Data_Observed<Buffer, Ethernet::Protocol> Observed;

    using Observed::attach;
    using Observed::detach;

    Buffer *alloc(Address dst, Protocol_Number prot, unsigned int size) {
        if (size > Ethernet::MTU) {
            return nullptr;
        }
        for (unsigned int i = 0; i < BUFFER_SIZE; ++i) {
            if (!_buffer[i].busy()) {
                _buffer[i].busy(true);
                _buffer[i].frame()->header.dst = dst;
                _buffer[i].frame()->header.src = _address;
                _buffer[i].frame()->header.prot = htons(prot);
                _buffer[i].size(sizeof(Ethernet::Header) + size);
                return &_buffer[i];
            }
        }
        return nullptr;
    }

    int send(Buffer *buf) {
        _sent = *buf;
        return static_cast<int>(buf->size());
    }

    void free(Buffer *buf) {
        if (buf->busy()) {
            buf->busy(false);
        }
    }

    int unmarshal(Buffer *buf, Address *src, Address *dst, void *data, unsigned int size) {
        unsigned int payload = 0;
        if (buf->size() > sizeof(Ethernet::Header)) {
            payload = buf->size() - sizeof(Ethernet::Header);
        }
        if (payload < size) {
            size = payload;
        }
        if (src != nullptr) {
            *src = buf->frame()->header.src;
        }
        if (dst != nullptr) {
            *dst = buf->frame()->header.dst;
        }
        std::memcpy(data, buf->frame()->payload, size);
        return static_cast<int>(size);
    }

    const Address &address() const {
        return _address;
    }

    Buffer *sent() {
        return &_sent;
    }

    // Hands the last sent frame back as an arriving one, exactly as the receive
    // thread of the real NIC does: whoever accepts it keeps the buffer, and a
    // frame nobody wants comes straight back to the pool.
    void deliver(unsigned int size) {
        Buffer *arriving = alloc(_sent.frame()->header.dst, ntohs(_sent.frame()->header.prot), 0);
        if (arriving == nullptr) {
            return;
        }
        *arriving->frame() = *_sent.frame();
        arriving->size(size);
        if (!Observed::notify(ntohs(arriving->frame()->header.prot), arriving)) {
            free(arriving);
        }
    }

    unsigned int in_use() {
        unsigned int used = 0;
        for (unsigned int i = 0; i < BUFFER_SIZE; ++i) {
            used += _buffer[i].busy() ? 1 : 0;
        }
        return used;
    }

 private:
    Address _address{0x02, 0x00, 0x00, 0x00, 0x00, 0x07};
    Buffer _buffer[BUFFER_SIZE];
    Buffer _sent;
};

class Test_Channel : public Protocol<Test_NIC> {
 public:
    explicit Test_Channel(Test_NIC *nic) : Protocol<Test_NIC>(nic) {
    }
};

typedef Communicator<Test_Channel> Test_Endpoint;

void the_stack_carries_a_message_end_to_end() {
    Test_NIC nic;
    Test_Channel channel(&nic);
    Test_Endpoint sensor(&channel, Test_Channel::Address(nic.address(), PORT_A));

    const char reading[] = "42";
    Message outgoing(reading, sizeof(reading));
    check(sensor.send(&outgoing), "the end-point sends");

    const Ethernet::Frame *frame = nic.sent()->frame();
    check(frame->header.dst == Ethernet::Address::BROADCAST,
          "the link-layer destination is always broadcast");
    check(ntohs(frame->header.prot) == Test_Channel::PROTO, "the frame carries our ethertype");
    check(nic.sent()->size() ==
                  sizeof(Ethernet::Header) + sizeof(Test_Channel::Header) + sizeof(reading),
          "the frame is exactly header plus header plus payload");

    Test_Channel::Header header;
    std::memcpy(&header, frame->payload, sizeof(header));
    check(header.from() == PORT_A, "the packet says which port asked");
    check(header.to() == Test_Channel::PORT_ANY, "and that it is addressed to every port");
    check(header.size() == sizeof(reading), "and how many bytes of payload it carries");

    nic.deliver(nic.sent()->size());
    check(nic.in_use() == 1, "the arriving frame is held by the end-point that wanted it");
    Message incoming;
    check(sensor.receive(&incoming), "the end-point receives it");
    check(incoming.size() == sizeof(reading) &&
                  std::memcmp(incoming.data(), reading, sizeof(reading)) == 0,
          "the payload arrives intact");
    check(nic.in_use() == 0, "and the buffer went back to the pool");
}

void a_port_is_only_read_by_its_own_end_point() {
    Test_NIC nic;
    Test_Channel channel(&nic);
    Test_Endpoint ecu(&channel, Test_Channel::Address(nic.address(), PORT_B));

    const char reading[] = "7";
    Message outgoing(reading, sizeof(reading));
    check(ecu.send(&outgoing), "the end-point sends");

    // Readdress the packet to a port nobody registered for.
    Test_Channel::Header header(PORT_B, PORT_A, sizeof(reading));
    std::memcpy(nic.sent()->frame()->payload, &header, sizeof(header));
    nic.deliver(nic.sent()->size());
    check(nic.in_use() == 0, "a packet for a port nobody reads goes back to the pool");

    nic.deliver(sizeof(Ethernet::Header) + 1);
    check(nic.in_use() == 0, "and so does one too short to hold a protocol header");
}

void a_stopped_end_point_stops_being_delivered_to() {
    Test_NIC nic;
    Test_Channel channel(&nic);
    Test_Endpoint sensor(&channel, Test_Channel::Address(nic.address(), PORT_A));

    const char reading[] = "1";
    Message outgoing(reading, sizeof(reading));
    sensor.send(&outgoing);

    sensor.stop();
    Message incoming;
    check(!sensor.receive(&incoming), "receive returns after stop instead of blocking");
    nic.deliver(nic.sent()->size());
    check(nic.in_use() == 0, "an end-point that stopped is left holding no buffer");
}

}  // namespace

int main() {
    ethernet_layout();
    protocol_addressing();
    protocol_header_is_network_order();
    message_clamps_to_its_capacity();
    ordered_list_selects_by_condition();
    list_is_a_bounded_queue();
    conditional_observer_notifies_only_its_condition();
    concurrent_observer_queues_and_releases();
    the_nic_counts_what_it_sends_and_what_it_refuses();
    the_receive_thread_delivers_what_was_already_queued();
    the_stack_carries_a_message_end_to_end();
    a_port_is_only_read_by_its_own_end_point();
    a_stopped_end_point_stops_being_delivered_to();

    if (failures != 0) {
        std::printf("unit tests: %u failed\n", failures);
        return 1;
    }
    std::printf("unit tests: all checks passed\n");
    return 0;
}
