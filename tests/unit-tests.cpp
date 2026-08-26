/**
 * unit-tests.cpp
 * INE5424 - P1 (Stage 1)
 *
 * The library checked without a socket. Two levels: the pieces on their own -
 * wire layouts, byte order, addressing, both Observer x Observed pairs and who
 * owns a buffer - and then the real stack, whole, with the wire replaced by a
 * bus this file provides. Nothing below Communicator is stood in for, so what
 * runs here is the same code the fleet runs; only the cable is different.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#include <arpa/inet.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#include "lib/include/stack.h"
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

// The data a Concurrent_Observed carries is a buffer, here as everywhere else:
// the specification writes the pair as Concurrent_Observed<Buffer<...>, Port>.
typedef Buffer<int> Slot;

class Queueing_Observer : public Concurrent_Observer<Slot, unsigned short> {};

void concurrent_observer_queues_and_releases() {
    Concurrent_Observed<Slot, unsigned short> observed;
    Queueing_Observer sensor;
    Queueing_Observer ecu;
    Slot first;
    Slot second;

    observed.attach(&sensor, PORT_A);
    observed.attach(&ecu, PORT_B);

    first.take();
    check(observed.notify(PORT_B, &first), "a port addresses the observer that owns it");
    check(ecu.updated() == &first, "the observer is released with the data");

    second.take();
    check(observed.notify_all(Channel::PORT_ANY, &second),
          "the logical broadcast reaches every observer");
    check(sensor.updated() == &second && ecu.updated() == &second,
          "and each of them is released with the data");

    sensor.stop();
    check(sensor.updated() == nullptr, "stop releases the reader with no data");
}

// The question the practical class asks in so many words - who owns a received
// buffer, and when is it released. One notification, two readers, one slot.
void the_last_reader_of_a_buffer_is_the_one_that_frees_it() {
    Concurrent_Observed<Slot, unsigned short> observed;
    Queueing_Observer ecu;
    Queueing_Observer actuator;
    Slot slot;

    observed.attach(&ecu, PORT_A);
    observed.attach(&actuator, PORT_B);

    slot.take();  // what the pool does when it hands the slot out
    check(slot.busy(), "a slot handed out by the pool is busy");

    check(observed.notify_all(Channel::PORT_ANY, &slot),
          "the logical broadcast reaches both end-points");
    check(ecu.updated() == &slot && actuator.updated() == &slot,
          "and hands the same buffer to both, which is what the count is for");

    check(slot.release() == 1, "the first reader to finish does not return the slot");
    check(slot.busy(), "because the other one is still reading it");
    check(slot.release() == 0, "the last reader is the one that returns it");
    check(!slot.busy(), "and only then is the slot free again");

    // A notification nobody wanted leaves the pool's own reference in place, so
    // the caller that allocated it is still the one that frees it.
    Slot unwanted;
    unwanted.take();
    check(!observed.notify(PORT_B + 1, &unwanted), "an unclaimed notification says so");
    check(unwanted.release() == 0, "and its buffer is released once, by whoever allocated it");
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
        return 0;  // an empty socket, which is not the same as a broken one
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
            return 0;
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

// A socket that fails once and then behaves. The layer above has nowhere to
// report the fault - the specified API has no error path - so what it has to do
// is count it and carry on, and this is what shows it does both.
class Faulty_Engine {
 protected:
    Faulty_Engine() : _address(0x02, 0x00, 0x00, 0x00, 0x00, 0x0E), _calls(0) {
    }
    ~Faulty_Engine() {
    }

    int send(const void *, unsigned int size) {
        return static_cast<int>(size);
    }

    int receive(void *frame, unsigned int size) {
        unsigned int call = _calls++;
        if (call == 0) {
            // The drain loop gives up on a fault, so wake it once more: a real
            // socket would be woken by the next frame to arrive.
            signal_event();
            return -1;
        }
        if (call > 1 || size < sizeof(Ethernet::Frame)) {
            return 0;
        }
        Ethernet::Frame *arriving = static_cast<Ethernet::Frame *>(frame);
        arriving->header.dst = Ethernet::Address::BROADCAST;
        arriving->header.src = Ethernet::Address(0x02, 0x00, 0x00, 0x00, 0x00, 0x0F);
        arriving->header.prot = htons(Channel::PROTO);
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
    std::atomic<unsigned int> _calls;
    Semaphore _event;
};

class Faulty_NIC : public NIC<Faulty_Engine> {
 public:
    using NIC::start;
};

void a_socket_that_fails_is_counted_and_the_thread_carries_on() {
    Arrival_Observer observer;
    Faulty_NIC nic;

    nic.attach(&observer, Channel::PROTO);
    nic.start();

    Buffer<Ethernet::Frame> *arrived = observer.awaited();
    check(arrived != nullptr, "the receive thread keeps draining after the socket failed once");
    if (arrived != nullptr) {
        nic.free(arrived);
    }
    check(nic.statistics().rx_errors.load() == 1, "the failure is counted rather than swallowed");
    check(nic.statistics().rx_packets.load() == 1,
          "and a read that failed is not counted as a frame in");

    nic.detach(&observer, Channel::PROTO);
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

// ---------------------------------------------------------------------------
// The whole stack, with only the wire replaced.
//
// A frame handed to one engine turns up in the inbox of every other engine on
// the bus, which is what QEMU's multicast socket does between VMs. A stack never
// receives what it sent, the same rule the real Engine applies to QEMU's echo.
// Membership changes only while this file's own thread is building or tearing a
// stack down, never while one is transmitting.
class Test_Bus {
 public:
    // Puts a frame on the wire without a stack having built it. It is the only
    // way to reach the frames a well-formed sender never produces.
    static void plant(const void *frame, unsigned int size) {
        for (Test_Bus *member : members()) {
            member->deposit(frame, size);
        }
    }

    // The last frame that went out, so the layout can be read off the bus
    // instead of out of the code that wrote it.
    static std::vector<unsigned char> last() {
        std::lock_guard<std::mutex> lock(wire_mutex());
        return wire();
    }

 protected:
    explicit Test_Bus(unsigned char host) : _address(0x02, 0x00, 0x00, 0x00, 0x00, host) {
        members().push_back(this);
    }

    ~Test_Bus() {
        std::vector<Test_Bus *> &all = members();
        for (unsigned int i = 0; i < all.size(); ++i) {
            if (all[i] == this) {
                all.erase(all.begin() + i);
                return;
            }
        }
    }

    int send(const void *frame, unsigned int size) {
        const unsigned char *bytes = static_cast<const unsigned char *>(frame);
        {
            std::lock_guard<std::mutex> lock(wire_mutex());
            wire().assign(bytes, bytes + size);
        }
        for (Test_Bus *member : members()) {
            if (member != this) {
                member->deposit(frame, size);
            }
        }
        return static_cast<int>(size);
    }

    int receive(void *frame, unsigned int size) {
        std::lock_guard<std::mutex> lock(_mutex);
        if (_inbox.empty()) {
            return 0;  // an empty wire, which is not a broken one
        }
        std::vector<unsigned char> first = std::move(_inbox.front());
        _inbox.pop_front();
        unsigned int length = static_cast<unsigned int>(first.size());
        if (length > size) {
            length = size;
        }
        std::memcpy(frame, first.data(), length);
        return static_cast<int>(length);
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
    void deposit(const void *frame, unsigned int size) {
        const unsigned char *bytes = static_cast<const unsigned char *>(frame);
        {
            std::lock_guard<std::mutex> lock(_mutex);
            _inbox.emplace_back(bytes, bytes + size);
        }
        _event.v();
    }

    static std::vector<Test_Bus *> &members() {
        static std::vector<Test_Bus *> all;
        return all;
    }
    static std::vector<unsigned char> &wire() {
        static std::vector<unsigned char> bytes;
        return bytes;
    }
    static std::mutex &wire_mutex() {
        static std::mutex guard;
        return guard;
    }

    Ethernet::Address _address;
    std::mutex _mutex;
    std::deque<std::vector<unsigned char>> _inbox;
    Semaphore _event;
};

// One engine type per host. Protocol keeps its NIC and its observed in statics,
// so two stacks of the same type would share them - the consequence the report
// records for that choice. Different engines give different NIC types, which
// give different Protocol types, which is one set of statics each.
template <unsigned char HOST>
class Bus_Engine : public Test_Bus {
 protected:
    Bus_Engine() : Test_Bus(HOST) {
    }
    ~Bus_Engine() {
    }
};

template <unsigned char HOST>
class Bus_NIC : public NIC<Bus_Engine<HOST>> {
 public:
    using NIC<Bus_Engine<HOST>>::start;
};

template <unsigned char HOST>
class Bus_Channel : public Protocol<Bus_NIC<HOST>> {
 public:
    explicit Bus_Channel(Bus_NIC<HOST> *nic) : Protocol<Bus_NIC<HOST>>(nic) {
    }
};

// Bounded waiting, so a path that stopped working fails the build instead of
// hanging it. Nothing here depends on the bound being generous.
class Latch {
 public:
    void arrive() {
        {
            std::lock_guard<std::mutex> lock(_mutex);
            ++_count;
        }
        _changed.notify_all();
    }

    bool reached(unsigned int target) {
        std::unique_lock<std::mutex> lock(_mutex);
        return _changed.wait_for(lock, std::chrono::seconds(10),
                                 [this, target] { return _count >= target; });
    }

 private:
    std::mutex _mutex;
    std::condition_variable _changed;
    unsigned int _count = 0;
};

// What the hosts exchange. A kind and a sequence number is all the pairing
// needs, and it keeps the payload a plain byte array, which is what M = {.*} is.
struct Exchange {
    std::uint8_t kind;
    std::uint32_t seq;
} __attribute__((packed));

const std::uint8_t ASK = 1;
const std::uint8_t ANSWER = 2;

typedef Bus_NIC<0x11> One_NIC;
typedef Bus_Channel<0x11> One_Channel;
typedef Communicator<One_Channel> One_Endpoint;

typedef Bus_NIC<0x12> Two_NIC;
typedef Bus_Channel<0x12> Two_Channel;
typedef Communicator<Two_Channel> Two_Endpoint;

typedef Bus_NIC<0x13> Lone_NIC;
typedef Bus_Channel<0x13> Lone_Channel;
typedef Communicator<Lone_Channel> Lone_Endpoint;

// Builds a frame the way a peer would, for the tests that need one the local
// stack did not produce.
unsigned int lay_out(Ethernet::Frame *frame, Ethernet::Protocol ethertype, unsigned short from,
                     unsigned short to, const Exchange &payload) {
    frame->header.dst = Ethernet::Address::BROADCAST;
    frame->header.src = Ethernet::Address(0x02, 0x00, 0x00, 0x00, 0x00, 0x99);
    frame->header.prot = htons(ethertype);
    Lone_Channel::Header header(from, to, sizeof(payload));
    std::memcpy(frame->payload, &header, sizeof(header));
    std::memcpy(frame->payload + sizeof(header), &payload, sizeof(payload));
    return sizeof(Ethernet::Header) + sizeof(header) + sizeof(payload);
}

// The general test: two hosts, three end-points, request and response in both
// directions, run for four times the buffer pool so nothing can quietly keep a
// slot. The second host has two end-points on purpose - every frame is addressed
// to the logical broadcast port, so each one has to reach both of them, and that
// is the fan-out the buffer's holder count exists for.
void the_whole_stack_carries_messages_between_two_hosts() {
    One_NIC one;
    One_Channel channel_one(&one);
    one.start();

    Two_NIC two;
    Two_Channel channel_two(&two);
    two.start();

    One_Endpoint sensor(&channel_one, One_Channel::Address(one.address(), PORT_A));
    Two_Endpoint ecu(&channel_two, Two_Channel::Address(two.address(), PORT_A));
    Two_Endpoint actuator(&channel_two, Two_Channel::Address(two.address(), PORT_B));

    const unsigned int ROUNDS = One_NIC::BUFFER_SIZE * 4;

    Latch asked_of_ecu;
    Latch asked_of_actuator;
    Latch answered;
    std::atomic<unsigned int> malformed{0};

    // Each end-point is driven the way the application drives one: a thread
    // blocked in receive() until the end-point is stopped.
    std::thread ecu_thread([&] {
        Message message;
        while (ecu.receive(&message)) {
            Exchange question;
            if (message.size() != sizeof(question)) {
                ++malformed;
                continue;
            }
            std::memcpy(&question, message.data(), sizeof(question));
            if (question.kind != ASK || question.seq >= ROUNDS) {
                ++malformed;
                continue;
            }
            asked_of_ecu.arrive();

            Exchange reply = {ANSWER, question.seq};
            Message outgoing(&reply, sizeof(reply));
            if (!ecu.send(&outgoing)) {
                ++malformed;
            }
        }
    });

    std::thread actuator_thread([&] {
        Message message;
        while (actuator.receive(&message)) {
            Exchange question;
            if (message.size() != sizeof(question)) {
                ++malformed;
                continue;
            }
            std::memcpy(&question, message.data(), sizeof(question));
            if (question.kind != ASK || question.seq >= ROUNDS) {
                ++malformed;
                continue;
            }
            asked_of_actuator.arrive();
        }
    });

    std::thread sensor_thread([&] {
        Message message;
        while (sensor.receive(&message)) {
            Exchange reply;
            if (message.size() != sizeof(reply)) {
                ++malformed;
                continue;
            }
            std::memcpy(&reply, message.data(), sizeof(reply));
            if (reply.kind != ANSWER || reply.seq >= ROUNDS) {
                ++malformed;
                continue;
            }
            answered.arrive();
        }
    });

    // One reading at a time, each answered before the next goes out, which is the
    // exchange the application makes. Firing all of them at once would instead
    // measure the buffer pool: every frame still queued for a reader is a slot
    // held, and the receive half would run dry. It cannot take the answer down
    // with it - the send half is reserved - but it is the pool doing its job,
    // and it is what the exhaustion test above is for.
    bool round_trip = true;
    for (unsigned int seq = 0; seq < ROUNDS && round_trip; ++seq) {
        Exchange question = {ASK, seq};
        Message outgoing(&question, sizeof(question));
        round_trip = sensor.send(&outgoing) && answered.reached(seq + 1);
    }
    check(round_trip, "every reading goes out and is answered before the next one");

    check(asked_of_ecu.reached(ROUNDS), "the first end-point of the other host heard them all");
    check(asked_of_actuator.reached(ROUNDS),
          "and so did the second, from the same frames: one buffer, two readers");
    check(answered.reached(ROUNDS), "and every answer came back to the end-point that asked");
    check(malformed.load() == 0, "with every payload intact, in both directions");

    sensor.stop();
    ecu.stop();
    actuator.stop();
    sensor_thread.join();
    ecu_thread.join();
    actuator_thread.join();

    // Four pools' worth of exchanges got through, so no slot was kept: one held
    // back per round would have starved the run long before the last of them.
    check(one.statistics().tx_packets.load() == ROUNDS,
          "the asking host counted one frame out per reading");
    check(two.statistics().rx_packets.load() == ROUNDS,
          "the answering host counted one frame in per reading");
    check(two.statistics().tx_packets.load() == ROUNDS, "and one answer out for each of them");
    check(one.statistics().rx_packets.load() == ROUNDS, "which the asking host counted in");
    check(one.statistics().rx_dropped.load() == 0 && two.statistics().rx_dropped.load() == 0,
          "neither host refused a frame");
    check(one.statistics().rx_errors.load() == 0 && two.statistics().rx_errors.load() == 0,
          "and the wire never reported a fault");
}

// Frames a sender of ours would never build, planted straight onto the wire.
// Each one has to come back to the pool, and the readable frame at the end is
// what proves it: after three pools' worth of them, a single slot kept would
// leave nothing to carry the last one.
void frames_that_cannot_be_read_go_back_to_the_pool() {
    Lone_NIC nic;
    Lone_Channel channel(&nic);
    nic.start();
    Lone_Endpoint endpoint(&channel, Lone_Channel::Address(nic.address(), PORT_A));

    const unsigned int FLOOD = Lone_NIC::BUFFER_SIZE * 3;
    Ethernet::Frame frame = {};
    Exchange payload = {ANSWER, 0};

    for (unsigned int i = 0; i < FLOOD; ++i) {
        // Our ethertype, addressed to a port nobody registered for.
        unsigned int size = lay_out(&frame, Lone_Channel::PROTO, PORT_B, PORT_B, payload);
        Test_Bus::plant(&frame, size);

        // Our ethertype, but too short to hold a protocol header.
        Test_Bus::plant(&frame, sizeof(Ethernet::Header) + 1);

        // Somebody else's ethertype, which the NIC refuses before the protocol.
        size = lay_out(&frame, Lone_Channel::PROTO + 1, PORT_B, Lone_Channel::PORT_ANY, payload);
        Test_Bus::plant(&frame, size);
    }

    Latch arrived;
    std::atomic<unsigned int> wrong{0};
    std::thread reader([&] {
        Message message;
        while (endpoint.receive(&message)) {
            Exchange incoming;
            if (message.size() != sizeof(incoming)) {
                ++wrong;
                continue;
            }
            std::memcpy(&incoming, message.data(), sizeof(incoming));
            if (incoming.kind != ANSWER) {
                ++wrong;
                continue;
            }
            arrived.arrive();
        }
    });

    // And now one this end-point can read. The wire is first in, first out, so
    // it is handled after every frame above it.
    unsigned int size = lay_out(&frame, Lone_Channel::PROTO, PORT_B, Lone_Channel::PORT_ANY,
                                payload);
    Test_Bus::plant(&frame, size);

    check(arrived.reached(1), "a readable frame still gets through after the unreadable ones");
    check(wrong.load() == 0, "and arrives intact");

    endpoint.stop();
    reader.join();

    check(nic.statistics().rx_packets.load() == 3 * FLOOD + 1, "every planted frame was read in");
    check(nic.statistics().rx_dropped.load() == FLOOD,
          "and the ones of somebody else's ethertype are the ones the NIC refused");
    check(nic.statistics().rx_errors.load() == 0, "none of which looked like a broken socket");
}

// The pool running dry is the one path with nothing else to fall back on:
// arrival is edge-triggered, so once the drain loop gives up, only a buffer
// coming back can wake it again.
void a_pool_that_runs_out_is_woken_by_a_buffer_coming_back() {
    Lone_NIC nic;
    Lone_Channel channel(&nic);
    nic.start();
    Lone_Endpoint endpoint(&channel, Lone_Channel::Address(nic.address(), PORT_A));

    // Twice the pool, with nobody reading yet: the drain loop fills every slot
    // of the receive half, gives up with the rest still on the wire, and no
    // further arrival is coming to tell it to try again.
    const unsigned int FRAMES = Lone_NIC::BUFFER_SIZE * 2;
    Ethernet::Frame frame = {};
    for (unsigned int seq = 0; seq < FRAMES; ++seq) {
        Exchange payload = {ANSWER, seq};
        unsigned int size = lay_out(&frame, Lone_Channel::PROTO, PORT_B, Lone_Channel::PORT_ANY,
                                    payload);
        Test_Bus::plant(&frame, size);
    }

    Latch arrived;
    std::atomic<unsigned int> wrong{0};
    std::atomic<unsigned int> seen{0};
    std::thread reader([&] {
        Message message;
        while (endpoint.receive(&message)) {
            Exchange incoming;
            if (message.size() != sizeof(incoming)) {
                ++wrong;
                continue;
            }
            std::memcpy(&incoming, message.data(), sizeof(incoming));
            if (incoming.kind != ANSWER || incoming.seq != seen.load()) {
                ++wrong;
                continue;
            }
            ++seen;
            arrived.arrive();
        }
    });

    check(arrived.reached(FRAMES),
          "every frame arrives, including the ones the drain loop had to leave on the wire");
    check(wrong.load() == 0, "in the order they were sent, each of them intact");

    endpoint.stop();
    reader.join();

    check(nic.statistics().rx_packets.load() == FRAMES, "and the NIC read in exactly that many");
    check(nic.statistics().rx_errors.load() == 0, "with no fault reported by the wire");
}

// The layout on the wire, read off the bus rather than out of the code that
// wrote it. This is the format the capture analyser decodes, so the two have to
// agree, and the analyser reads it from these same declarations.
void a_sent_frame_has_the_layout_the_capture_expects() {
    Lone_NIC nic;
    Lone_Channel channel(&nic);
    nic.start();
    Lone_Endpoint sensor(&channel, Lone_Channel::Address(nic.address(), PORT_A));

    const char reading[] = "42";
    Message outgoing(reading, sizeof(reading));
    check(sensor.send(&outgoing), "the end-point sends");

    std::vector<unsigned char> wire = Test_Bus::last();
    check(wire.size() == sizeof(Ethernet::Header) + sizeof(Lone_Channel::Header) + sizeof(reading),
          "the frame is exactly header plus header plus payload");

    Ethernet::Header ethernet;
    std::memcpy(&ethernet, wire.data(), sizeof(ethernet));
    check(ethernet.dst == Ethernet::Address::BROADCAST,
          "the link-layer destination is always broadcast");
    check(ethernet.src == nic.address(), "the source is this interface's own address");
    check(ntohs(ethernet.prot) == Lone_Channel::PROTO, "and the frame carries our ethertype");

    Lone_Channel::Header header;
    std::memcpy(&header, wire.data() + sizeof(Ethernet::Header), sizeof(header));
    check(header.from() == PORT_A, "the packet says which port asked");
    check(header.to() == Lone_Channel::PORT_ANY, "and that it is addressed to every port");
    check(header.size() == sizeof(reading), "and how many bytes of payload it carries");
    check(std::memcmp(wire.data() + sizeof(Ethernet::Header) + sizeof(header), reading,
                      sizeof(reading)) == 0,
          "with the payload the application handed over, unchanged");
}

// Leaving is a one-way door, and it has to leave nothing behind: no buffer held
// by a reader that stopped, and no delivery to an end-point that is gone.
void a_stopped_end_point_stops_being_delivered_to() {
    Lone_NIC nic;
    Lone_Channel channel(&nic);
    nic.start();
    Lone_Endpoint sensor(&channel, Lone_Channel::Address(nic.address(), PORT_A));

    sensor.stop();
    Message incoming;
    check(!sensor.receive(&incoming), "receive returns after stop instead of blocking");

    // Frames keep arriving after it left. They have to go back to the pool, and
    // the pool has to still be whole afterwards.
    const unsigned int AFTERWARDS = Lone_NIC::BUFFER_SIZE * 2;
    Ethernet::Frame frame = {};
    Exchange payload = {ANSWER, 0};
    for (unsigned int i = 0; i < AFTERWARDS; ++i) {
        unsigned int size = lay_out(&frame, Lone_Channel::PROTO, PORT_B, Lone_Channel::PORT_ANY,
                                    payload);
        Test_Bus::plant(&frame, size);
    }

    // A second end-point on the same port proves the pool survived: it only ever
    // gets a buffer if there is one to give it.
    Lone_Endpoint replacement(&channel, Lone_Channel::Address(nic.address(), PORT_A));
    Latch arrived;
    std::thread reader([&] {
        Message message;
        while (replacement.receive(&message)) {
            arrived.arrive();
        }
    });

    unsigned int size = lay_out(&frame, Lone_Channel::PROTO, PORT_B, Lone_Channel::PORT_ANY,
                                payload);
    Test_Bus::plant(&frame, size);
    check(arrived.reached(1), "the end-point that took its place is delivered to");

    replacement.stop();
    reader.join();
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
    the_last_reader_of_a_buffer_is_the_one_that_frees_it();
    the_nic_counts_what_it_sends_and_what_it_refuses();
    the_receive_thread_delivers_what_was_already_queued();
    a_socket_that_fails_is_counted_and_the_thread_carries_on();
    a_sent_frame_has_the_layout_the_capture_expects();
    frames_that_cannot_be_read_go_back_to_the_pool();
    a_pool_that_runs_out_is_woken_by_a_buffer_coming_back();
    a_stopped_end_point_stops_being_delivered_to();
    the_whole_stack_carries_messages_between_two_hosts();

    if (failures != 0) {
        std::printf("unit tests: %u failed\n", failures);
        return 1;
    }
    std::printf("unit tests: all checks passed\n");
    return 0;
}
