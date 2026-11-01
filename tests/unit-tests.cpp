/**
 * unit-tests.cpp
 * INE5424
 *
 * The library checked without a socket, at two levels. First the pieces alone:
 * wire layouts, byte order, addressing, both Observer x Observed pairs, and who
 * owns a buffer. Then the whole stack, with the wire swapped for a bus this file
 * provides. Only the transport is stood in for, so everything from the NIC up is
 * the same code the fleet runs.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#include <arpa/inet.h>
#include <sched.h>
#include <signal.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "lib/include/local_bus.h"
#include "lib/include/stack.h"
#include "lib/include/utils/list.h"
#include "lib/include/utils/semaphore.h"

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

// The GPS driver only exists inside the VMs. Every engine on the host answers
// with this cell, which a test moves to move the "vehicle". It starts in the
// middle of quadrant 1.
std::atomic<short> host_x{250};
std::atomic<short> host_y{250};

void place(short x, short y) {
    host_x = x;
    host_y = y;
}

// The clock driver only exists inside the VMs. An engine on the host reads
// CLOCK_MONOTONIC instead, the kernel time the driver adds its offset to, plus
// an offset of its own that a test can move.
class Host_Clock {
 protected:
    long long kernel_time() {
        timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        return static_cast<long long>(now.tv_sec) * 1000000000LL + now.tv_nsec;
    }
    long long clock_now() {
        return kernel_time() + _offset;
    }
    void adjust_clock(long long delta) {
        _offset += delta;
    }
    Position position() {
        return Position(host_x, host_y);
    }

 private:
    long long _offset = 0;
};

// No PTP runs over these engines, so nothing would ever let their end-points
// through: the gate stays open.
class Open_Gate {
 protected:
    void wait_synchronized() {
    }
    void synchronized() {
    }
};

class Counter {
 public:
    unsigned int next() {
        _mutex.p();
        unsigned int value = _value++;
        _mutex.v();
        return value;
    }

    void increment() {
        _mutex.p();
        ++_value;
        _mutex.v();
    }

    unsigned int value() {
        _mutex.p();
        unsigned int value = _value;
        _mutex.v();
        return value;
    }

 private:
    unsigned int _value = 0;
    Semaphore _mutex{1};
};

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
    const Ethernet::Address host(0x02, 0x00, 0x00, 0x00, 0x00, 0x07);
    Channel::Header header(host, 0x0102, 0x0304, 0x0506, 0x0708090A0B0C0D0ELL,
                           Position(0x1112, 0x1314));
    check(header.host() == host && header.from() == 0x0102 && header.to() == 0x0304 &&
                  header.size() == 0x0506 && header.timestamp() == 0x0708090A0B0C0D0ELL &&
                  header.position() == Position(0x1112, 0x1314),
          "header fields survive the round trip");

    unsigned char wire[sizeof(Channel::Header)];
    std::memcpy(wire, &header, sizeof(wire));
    const unsigned char expected[] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x07, 0x01, 0x02, 0x03, 0x04,
                                      0x05, 0x06, 0x11, 0x12, 0x13, 0x14, 0x07, 0x08, 0x09, 0x0A,
                                      0x0B, 0x0C, 0x0D, 0x0E};
    check(std::memcmp(wire, expected, sizeof(wire)) == 0, "header goes out in network order");
    check(sizeof(Channel::Packet) == sizeof(Channel::Header) + Channel::MTU,
          "a packet is its header followed by its data");
    check(Channel::Header().position() == Position(),
          "a header that was never given a position is off the grid, in no quadrant");
}

// The quadrant is derived from the cell and nowhere else; the edges are where a
// wrong comparison would show.
void a_position_falls_in_the_right_quadrant() {
    check(Position(0, 0).quadrant() == 1 && Position(499, 499).quadrant() == 1,
          "the corners of quadrant 1 are in it");
    check(Position(500, 0).quadrant() == 2 && Position(999, 499).quadrant() == 2,
          "and those of quadrant 2");
    check(Position(500, 500).quadrant() == 3 && Position(999, 999).quadrant() == 3,
          "and those of quadrant 3");
    check(Position(0, 500).quadrant() == 4 && Position(499, 999).quadrant() == 4,
          "and those of quadrant 4");
    check(Position().quadrant() == Position::NO_QUADRANT && !Position().on_grid(),
          "a default position is in none");
    check(Position(-1, 5).quadrant() == Position::NO_QUADRANT &&
                  Position(5, 1000).quadrant() == Position::NO_QUADRANT,
          "and neither is anything off the edge of the grid");
}

void message_clamps_to_its_capacity() {
    unsigned char oversized[Message::MAX_SIZE * 2];
    std::memset(oversized, 0xAB, sizeof(oversized));

    Message message(oversized, sizeof(oversized));
    check(message.size() == Message::MAX_SIZE, "a message never grows past its capacity");
    check(static_cast<const unsigned char *>(message.data())[0] == 0xAB, "the payload is kept");

    Message empty;
    check(empty.size() == 0, "a fresh message is empty");
    check(empty.origin().paddr == Ethernet::Address() && empty.origin().port == 0,
          "and has no origin until one is delivered");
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

// Protected destructor on purpose: the observed half is always a base class,
// never an object of its own.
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

// A Concurrent_Observed carries a buffer here as everywhere else. The
// specification names Conditional_Data_Observer for the protocol's typedef, but
// Communicator inherits Concurrent_Observer, so the two only line up if the
// protocol is observed by the concurrent pair.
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

// Both observed lists have a fixed capacity, so both can be handed one observer
// more than they hold. Refusing loudly is the point: an attach that failed
// quietly would leave an end-point that never receives anything and nothing to
// say why.
void an_observed_refuses_more_observers_than_it_holds() {
    Conditional_Observed conditional;
    Counting_Observer conditional_observers[Conditional_Observed::MAX_OBSERVERS + 1];
    unsigned int accepted = 0;
    bool refused = false;
    for (Counting_Observer &observer : conditional_observers) {
        try {
            conditional.attach(&observer, 1);
            ++accepted;
        } catch (const std::length_error &) {
            refused = true;
        }
    }
    check(accepted == Conditional_Observed::MAX_OBSERVERS, "the list takes what it holds");
    check(refused, "and refuses the one past it instead of dropping it in silence");
    for (unsigned int i = 0; i < accepted; ++i) {
        conditional.detach(&conditional_observers[i], 1);
    }

    typedef Concurrent_Observed<Slot, unsigned short> Concurrent;
    Concurrent concurrent;
    Queueing_Observer concurrent_observers[Concurrent::MAX_OBSERVERS + 1];
    accepted = 0;
    refused = false;
    for (Queueing_Observer &observer : concurrent_observers) {
        try {
            concurrent.attach(&observer, PORT_A);
            ++accepted;
        } catch (const std::length_error &) {
            refused = true;
        }
    }
    check(accepted == Concurrent::MAX_OBSERVERS, "the concurrent pair holds as many");
    check(refused, "and refuses one more the same way");
    for (unsigned int i = 0; i < accepted; ++i) {
        concurrent.detach(&concurrent_observers[i], PORT_A);
    }
}

// Who owns a received buffer, and when it is released. One notification, two
// readers, one slot.
void the_last_reader_of_a_buffer_is_the_one_that_frees_it() {
    Concurrent_Observed<Slot, unsigned short> observed;
    Queueing_Observer ecu;
    Queueing_Observer actuator;
    Slot slot;

    observed.attach(&ecu, PORT_A);
    observed.attach(&actuator, PORT_B);

    slot.take();  // what the pool does when handing a slot out
    check(slot.busy(), "a slot handed out by the pool is busy");

    check(observed.notify_all(Channel::PORT_ANY, &slot),
          "the logical broadcast reaches both end-points");
    check(ecu.updated() == &slot && actuator.updated() == &slot,
          "and hands the same buffer to both, which is what the count is for");

    check(slot.release() == 1, "the first reader to finish does not return the slot");
    check(slot.busy(), "because the other one is still reading it");
    check(slot.release() == 0, "the last reader is the one that returns it");
    check(!slot.busy(), "and only then is the slot free again");

    // A notification nobody wanted leaves the pool's reference alone, so whoever
    // allocated the slot is still the one who frees it.
    Slot unwanted;
    unwanted.take();
    check(!observed.notify(PORT_B + 1, &unwanted), "an unclaimed notification says so");
    check(unwanted.release() == 0, "and its buffer is released once, by whoever allocated it");
}

// A transport that goes nowhere, so the real NIC can run without a socket. It
// is also what gets NIC::send(Address, ...) compiled at all: the specification
// declares it, the data path never calls it, and an uncalled member of a class
// template is never instantiated.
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
        return 0;  // empty socket, which is not a broken one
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

// NIC's constructor is protected, so specialising it is the only way to get
// one, which is what the library's own facade does.
class Idle_NIC : public NIC<Idle_Engine> {};

// Hands over two frames and then reports an empty socket, so the receive side of
// the real NIC runs without one: the thread start() creates, the drain, the
// demultiplexing by ethertype including a frame it has to reject, and the join
// in the destructor. Reporting the socket empty after a fixed number of frames
// is what this engine adds. The rejected frame goes first, so the drop is
// already counted by the time the observer wakes up.
class Two_Frame_Engine {
 protected:
    Two_Frame_Engine() : _address(0x02, 0x00, 0x00, 0x00, 0x00, 0x0B) {
    }
    ~Two_Frame_Engine() {
    }

    static const unsigned short FOREIGN_PROTOCOL = 0x88B6;

    int send(const void *, unsigned int size) {
        return static_cast<int>(size);
    }

    int receive(void *frame, unsigned int size) {
        unsigned int order = _delivered.next();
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
    Counter _delivered;
    Semaphore _event;
};

class Arrival_NIC : public NIC<Two_Frame_Engine> {
 public:
    using NIC::start;
    using NIC::stop;
};

// Where the protocol sits: notified from the receive thread, and passes the
// buffer on to whoever is waiting.
class Arrival_Observer
        : public Conditional_Data_Observer<Buffer<Ethernet::Frame>, Ethernet::Protocol> {
 public:
    void update(Conditionally_Data_Observed<Buffer<Ethernet::Frame>, Ethernet::Protocol> *,
                Ethernet::Protocol, Buffer<Ethernet::Frame> *buf) override {
        std::lock_guard<std::mutex> lock(_mutex);
        _arrived = buf;
        _ready.notify_one();
    }

    // Bounded so a broken receive path fails the build instead of hanging it.
    // Nothing here depends on the bound being generous.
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
    nic.start();  // idempotent, the facade calls it on every entry

    Buffer<Ethernet::Frame> *arrived = observer.awaited();
    check(arrived != nullptr, "the first drain collects what was queued before any notification");
    if (arrived != nullptr) {
        check(arrived->frame()->header.prot == htons(Channel::PROTO),
              "and the frame is demultiplexed to the observer of its ethertype");
        check(arrived->size() == sizeof(Ethernet::Header), "with the length it arrived with");
        nic.free(arrived);
    }
    check(nic.statistics().rx_packets == 2 &&
                  nic.statistics().rx_bytes == 2 * sizeof(Ethernet::Header),
          "the NIC counted both frames in");
    check(nic.statistics().rx_dropped == 1,
          "and counted the one whose ethertype nobody had attached for");

    nic.stop();
    nic.detach(&observer, Channel::PROTO);
}

// A socket that fails once and then behaves. The layer above has no error path
// in the specified API, so all it can do is count the fault and carry on. This
// checks that it does both.
class Faulty_Engine {
 protected:
    Faulty_Engine() : _address(0x02, 0x00, 0x00, 0x00, 0x00, 0x0E) {
    }
    ~Faulty_Engine() {
    }

    int send(const void *, unsigned int size) {
        return static_cast<int>(size);
    }

    int receive(void *frame, unsigned int size) {
        unsigned int call = _calls.next();
        if (call == 0) {
            // The drain gives up on a fault, so wake it again; with a real
            // socket the next frame to arrive would do that.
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
    Counter _calls;
    Semaphore _event;
};

class Faulty_NIC : public NIC<Faulty_Engine> {
 public:
    using NIC::start;
    using NIC::stop;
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
    check(nic.statistics().rx_errors == 1, "the failure is counted rather than swallowed");
    check(nic.statistics().rx_packets == 1, "and a read that failed is not counted as a frame in");

    nic.stop();
    nic.detach(&observer, Channel::PROTO);
}

void the_nic_counts_what_it_sends_and_what_it_refuses() {
    Idle_NIC nic;
    const char reading[] = "42";

    check(nic.send(Ethernet::Address::BROADCAST, Channel::PROTO, reading, sizeof(reading)) > 0,
          "the address-oriented send hands the frame to the transport");
    check(nic.statistics().tx_packets == 1 &&
                  nic.statistics().tx_bytes == sizeof(Ethernet::Header) + sizeof(reading),
          "and the counters the specification puts inside the NIC record it");

    check(nic.send(Ethernet::Address::BROADCAST, Channel::PROTO, reading, Ethernet::MTU + 1) < 0,
          "a payload past the MTU is refused instead of truncated");
    check(nic.statistics().tx_errors == 1, "and the refusal is counted too");
}

// ---------------------------------------------------------------------------
// The whole stack, with only the wire replaced.
//
// A frame given to one engine lands in the inbox of every other engine on the
// bus, which is what QEMU's multicast socket does between VMs. A stack never
// receives what it sent, the same rule the real Engine applies to QEMU's echo.
// Membership only changes while this file's thread is building or tearing down a
// stack, never while one is transmitting.
class Test_Bus : protected Host_Clock, protected Open_Gate {
 public:
    // Puts a frame on the wire that no stack built, which is the only way to
    // produce the ones a well-formed sender never would.
    static void plant(const void *frame, unsigned int size) {
        for (Test_Bus *member : members()) {
            member->deposit(frame, size);
        }
    }

    // The last frame sent, so the layout can be read off the bus rather than out
    // of the code that wrote it.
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
            return 0;  // empty wire, which is not a broken one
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
// so two stacks of the same type would share them. Different engines give
// different NIC types, which give different Protocol types, so each host ends up
// with a set of statics of its own.
template <unsigned char HOST>
class Bus_Engine : public Test_Bus {
 protected:
    Bus_Engine() : Test_Bus(HOST) {
    }
    ~Bus_Engine() {
    }
};

// A stack built by hand honours the same order the facade does: the receive
// thread stops before anything it notifies begins to be destroyed.
template <unsigned char HOST>
class Bus_NIC : public NIC<Bus_Engine<HOST>> {
 public:
    using NIC<Bus_Engine<HOST>>::start;
    using NIC<Bus_Engine<HOST>>::stop;
};

template <unsigned char HOST>
class Bus_Channel : public Protocol<Bus_NIC<HOST>> {
 public:
    explicit Bus_Channel(Bus_NIC<HOST> *nic) : Protocol<Bus_NIC<HOST>>(nic) {
    }
};

// Bounded waiting, so a path that stopped working fails the build instead of
// hanging it. The exact bound does not matter, only that there is one.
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
// needs, and it keeps the payload a plain byte array, which is what M = {.*}
// means.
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

// Builds a frame the way a peer would, for tests that need one the local stack
// did not produce. The peer is at `peer`, in the host's own quadrant unless a
// test says otherwise.
unsigned int lay_out(Ethernet::Frame *frame, Ethernet::Protocol ethertype, unsigned short from,
                     unsigned short to, const Exchange &payload,
                     Position peer = Position(250, 250)) {
    frame->header.dst = Ethernet::Address::BROADCAST;
    frame->header.src = Ethernet::Address(0x02, 0x00, 0x00, 0x00, 0x00, 0x99);
    frame->header.prot = htons(ethertype);
    Lone_Channel::Header header(Ethernet::Address::BROADCAST, from, to, sizeof(payload), 0, peer);
    std::memcpy(frame->payload, &header, sizeof(header));
    std::memcpy(frame->payload + sizeof(header), &payload, sizeof(payload));
    return sizeof(Ethernet::Header) + sizeof(header) + sizeof(payload);
}

// The general test: two hosts, three end-points, requests and responses both
// ways, run for four times the buffer pool so nothing can quietly hold a slot.
// The second host has two end-points on purpose. Every frame goes to the logical
// broadcast port, so each has to reach both of them, and that fan-out is what
// the buffer's holder count is for.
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
    Counter malformed;

    // Each end-point is driven the way the application drives one: a thread
    // sitting in receive() until the end-point is stopped.
    std::thread ecu_thread([&] {
        Message message;
        while (ecu.receive(&message)) {
            Exchange question;
            if (message.size() != sizeof(question)) {
                malformed.increment();
                continue;
            }
            std::memcpy(&question, message.data(), sizeof(question));
            if (question.kind != ASK || question.seq >= ROUNDS) {
                malformed.increment();
                continue;
            }
            asked_of_ecu.arrive();

            Exchange reply = {ANSWER, question.seq};
            Message outgoing(&reply, sizeof(reply));
            if (!ecu.send(&outgoing)) {
                malformed.increment();
            }
        }
    });

    std::thread actuator_thread([&] {
        Message message;
        while (actuator.receive(&message)) {
            Exchange question;
            if (message.size() != sizeof(question)) {
                malformed.increment();
                continue;
            }
            std::memcpy(&question, message.data(), sizeof(question));
            if (question.kind != ASK || question.seq >= ROUNDS) {
                malformed.increment();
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
                malformed.increment();
                continue;
            }
            std::memcpy(&reply, message.data(), sizeof(reply));
            if (reply.kind != ANSWER || reply.seq >= ROUNDS) {
                malformed.increment();
                continue;
            }
            answered.arrive();
        }
    });

    // One reading at a time, each answered before the next goes out, the way the
    // application does it. Sending them all at once would measure the buffer
    // pool instead: every frame queued for a reader holds a slot, and the
    // receive half would run dry. That is what
    // a_pool_that_runs_out_is_woken_by_a_buffer_coming_back covers.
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

    sensor.stop();
    ecu.stop();
    actuator.stop();
    sensor_thread.join();
    ecu_thread.join();
    actuator_thread.join();

    check(malformed.value() == 0, "with every payload intact, in both directions");

    // Four pools' worth of exchanges got through, so nothing was kept: one slot
    // held back per round would have starved the run long before the end.
    check(one.statistics().tx_packets == ROUNDS,
          "the asking host counted one frame out per reading");
    check(two.statistics().rx_packets == ROUNDS,
          "the answering host counted one frame in per reading");
    check(two.statistics().tx_packets == ROUNDS, "and one answer out for each of them");
    check(one.statistics().rx_packets == ROUNDS, "which the asking host counted in");
    check(one.statistics().rx_dropped == 0 && two.statistics().rx_dropped == 0,
          "neither host refused a frame");
    check(one.statistics().rx_errors == 0 && two.statistics().rx_errors == 0,
          "and the wire never reported a fault");

    one.stop();
    two.stop();
}

// Frames none of our senders would build, put straight onto the wire. Each has
// to find its way back to the pool, and the readable frame at the end proves it:
// three frames per round over three pools of rounds is nine pools' worth, so one
// slot kept back would leave nothing to carry the last one.
void frames_that_cannot_be_read_go_back_to_the_pool() {
    Lone_NIC nic;
    Lone_Channel channel(&nic);
    nic.start();
    Lone_Endpoint endpoint(&channel, Lone_Channel::Address(nic.address(), PORT_A));

    const unsigned int FLOOD = Lone_NIC::BUFFER_SIZE * 3;
    Ethernet::Frame frame = {};
    Exchange payload = {ANSWER, 0};

    for (unsigned int i = 0; i < FLOOD; ++i) {
        // Our ethertype, sent to a port nobody registered for.
        unsigned int size = lay_out(&frame, Lone_Channel::PROTO, PORT_B, PORT_B, payload);
        Test_Bus::plant(&frame, size);

        // Our ethertype, too short to hold a protocol header.
        Test_Bus::plant(&frame, sizeof(Ethernet::Header) + 1);

        // Someone else's ethertype, refused by the NIC before the protocol.
        size = lay_out(&frame, Lone_Channel::PROTO + 1, PORT_B, Lone_Channel::PORT_ANY, payload);
        Test_Bus::plant(&frame, size);
    }

    Latch arrived;
    Counter wrong;
    std::thread reader([&] {
        Message message;
        while (endpoint.receive(&message)) {
            Exchange incoming;
            if (message.size() != sizeof(incoming)) {
                wrong.increment();
                continue;
            }
            std::memcpy(&incoming, message.data(), sizeof(incoming));
            if (incoming.kind != ANSWER) {
                wrong.increment();
                continue;
            }
            arrived.arrive();
        }
    });

    // Now one this end-point can read. The wire is first in, first out, so it
    // arrives after all the frames above.
    unsigned int size =
            lay_out(&frame, Lone_Channel::PROTO, PORT_B, Lone_Channel::PORT_ANY, payload);
    Test_Bus::plant(&frame, size);

    check(arrived.reached(1), "a readable frame still gets through after the unreadable ones");

    endpoint.stop();
    reader.join();

    check(wrong.value() == 0, "and arrives intact");

    check(nic.statistics().rx_packets == 3 * FLOOD + 1, "every planted frame was read in");
    check(nic.statistics().rx_dropped == FLOOD,
          "and the ones of somebody else's ethertype are the ones the NIC refused");
    check(nic.statistics().rx_errors == 0, "none of which looked like a broken socket");

    nic.stop();
}

// The pool running dry has nothing to fall back on: arrival is edge-triggered,
// so once the drain gives up, only a returning buffer can wake it.
void a_pool_that_runs_out_is_woken_by_a_buffer_coming_back() {
    Lone_NIC nic;
    Lone_Channel channel(&nic);
    nic.start();
    Lone_Endpoint endpoint(&channel, Lone_Channel::Address(nic.address(), PORT_A));

    // Twice the pool with nobody reading yet: the drain fills the receive half,
    // gives up with the rest still on the wire, and no further arrival is coming
    // to tell it to try again.
    const unsigned int FRAMES = Lone_NIC::BUFFER_SIZE * 2;
    Ethernet::Frame frame = {};
    for (unsigned int seq = 0; seq < FRAMES; ++seq) {
        Exchange payload = {ANSWER, seq};
        unsigned int size =
                lay_out(&frame, Lone_Channel::PROTO, PORT_B, Lone_Channel::PORT_ANY, payload);
        Test_Bus::plant(&frame, size);
    }

    Latch arrived;
    Counter wrong;
    std::thread reader([&] {
        unsigned int seen = 0;
        Message message;
        while (endpoint.receive(&message)) {
            Exchange incoming;
            if (message.size() != sizeof(incoming)) {
                wrong.increment();
                continue;
            }
            std::memcpy(&incoming, message.data(), sizeof(incoming));
            if (incoming.kind != ANSWER || incoming.seq != seen) {
                wrong.increment();
                continue;
            }
            ++seen;
            arrived.arrive();
        }
    });

    check(arrived.reached(FRAMES),
          "every frame arrives, including the ones the drain loop had to leave on the wire");

    endpoint.stop();
    reader.join();

    check(wrong.value() == 0, "in the order they were sent, each of them intact");

    check(nic.statistics().rx_packets == FRAMES, "and the NIC read in exactly that many");
    check(nic.statistics().rx_errors == 0, "with no fault reported by the wire");

    nic.stop();
}

// ---------------------------------------------------------------------------
// Why the receive thread drains the socket instead of taking one frame per
// wake-up. signal(7): "Standard signals do not queue [...] only one instance of
// the signal is marked as pending." A burst therefore raises one SIGIO that
// survives, and the rest of it would sit in the socket with nothing left coming
// to collect it. a_burst_on_a_real_socket_raises_one_sigio shows the kernel
// doing that; this test shows what it costs a reader that does not drain.
//
// This wire raises a wake-up only when none is already pending, and is an
// ordinary test wire otherwise. Frames are planted through the class because the
// NIC owns its engine privately.
class Coalescing_Wire : protected Host_Clock, protected Open_Gate {
 public:
    static void reset() {
        state().inbox.clear();
        state().pending = false;
        state().wakeups = 0;
    }

    static void plant(const void *frame, unsigned int size) {
        const unsigned char *bytes = static_cast<const unsigned char *>(frame);
        bool raise = false;
        {
            std::lock_guard<std::mutex> lock(guard());
            state().inbox.emplace_back(bytes, bytes + size);
            raise = !state().pending;
            state().pending = true;
            if (raise) {
                ++state().wakeups;
            }
        }
        if (raise) {
            event().v();
        }
    }

    // A whole burst queued behind a single edge-triggered notification: the
    // frames all land in one critical section and raise at most one wake-up, the
    // way a run of arrivals sits in the socket behind one SIGIO. Planting them
    // one by one instead lets the reader re-park mid-burst and a later frame
    // raise a second wake-up, which is the arrival pattern this does not model.
    static void plant_burst(const void *frame, unsigned int size, unsigned int count) {
        const unsigned char *bytes = static_cast<const unsigned char *>(frame);
        bool raise = false;
        {
            std::lock_guard<std::mutex> lock(guard());
            for (unsigned int i = 0; i < count; ++i) {
                state().inbox.emplace_back(bytes, bytes + size);
            }
            raise = !state().pending;
            state().pending = true;
            if (raise) {
                ++state().wakeups;
            }
        }
        if (raise) {
            event().v();
        }
    }

    static unsigned int queued() {
        std::lock_guard<std::mutex> lock(guard());
        return static_cast<unsigned int>(state().inbox.size());
    }

    static unsigned int wakeups() {
        std::lock_guard<std::mutex> lock(guard());
        return state().wakeups;
    }

 protected:
    Coalescing_Wire() : _address(0x02, 0x00, 0x00, 0x00, 0x00, 0x21) {
    }
    ~Coalescing_Wire() {
    }

    int send(const void *, unsigned int size) {
        return static_cast<int>(size);
    }

    int receive(void *frame, unsigned int size) {
        std::vector<unsigned char> first;
        {
            std::lock_guard<std::mutex> lock(guard());
            if (state().inbox.empty()) {
                return 0;
            }
            first = std::move(state().inbox.front());
            state().inbox.pop_front();
        }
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

    // Consuming the wake-up is what lets the next arrival raise one, the way the
    // kernel clears a pending signal on delivery.
    void wait_event() {
        event().p();
        std::lock_guard<std::mutex> lock(guard());
        state().pending = false;
    }

    // The NIC waking itself, with no signal involved, so never coalesced.
    void signal_event() {
        event().v();
    }

 private:
    struct Wire {
        std::deque<std::vector<unsigned char>> inbox;
        bool pending = false;
        unsigned int wakeups = 0;
    };

    static Wire &state() {
        static Wire wire;
        return wire;
    }
    static std::mutex &guard() {
        static std::mutex lock;
        return lock;
    }
    static Semaphore &event() {
        static Semaphore raised;
        return raised;
    }

    Ethernet::Address _address;
};

class One_Frame_Per_Wakeup : public Coalescing_Wire {
 public:
    using Coalescing_Wire::receive;
    using Coalescing_Wire::wait_event;
};

class Coalescing_NIC : public NIC<Coalescing_Wire> {
 public:
    using NIC::start;
    using NIC::stop;
};

class Coalescing_Channel : public Protocol<Coalescing_NIC> {
 public:
    explicit Coalescing_Channel(Coalescing_NIC *nic) : Protocol<Coalescing_NIC>(nic) {
    }
};

typedef Communicator<Coalescing_Channel> Coalescing_Endpoint;

void a_burst_coalesces_into_one_wakeup_so_the_socket_has_to_be_drained() {
    const unsigned int BURST = 32;

    Ethernet::Frame frame = {};
    Exchange payload = {ANSWER, 0};
    unsigned int size =
            lay_out(&frame, Coalescing_Channel::PROTO, PORT_B, Coalescing_Channel::PORT_ANY,
                    payload);

    {
        Coalescing_Wire::reset();
        One_Frame_Per_Wakeup wire;
        for (unsigned int i = 0; i < BURST; ++i) {
            Coalescing_Wire::plant(&frame, size);
        }
        check(Coalescing_Wire::wakeups() == 1, "a burst of frames raises a single wake-up");

        wire.wait_event();
        Ethernet::Frame taken = {};
        check(wire.receive(&taken, sizeof(taken)) > 0, "which delivers one frame");
        check(Coalescing_Wire::queued() == BURST - 1,
              "and leaves the rest of the burst unread, with no wake-up left to fetch them");
    }

    {
        Coalescing_Wire::reset();
        Coalescing_NIC nic;
        Coalescing_Channel channel(&nic);
        nic.start();
        Coalescing_Endpoint endpoint(&channel,
                                     Coalescing_Channel::Address(nic.address(), PORT_A));

        Latch arrived;
        std::thread reader([&] {
            Message message;
            while (endpoint.receive(&message)) {
                arrived.arrive();
            }
        });

        // One frame first, so the burst below lands on a thread already back in
        // wait_event(). Planted before it, the unconditional first drain would
        // collect everything and never exercise the coalescing.
        Coalescing_Wire::plant(&frame, size);
        check(arrived.reached(1), "the receive thread delivers a lone frame");

        unsigned int before = Coalescing_Wire::wakeups();
        Coalescing_Wire::plant_burst(&frame, size, BURST);
        check(arrived.reached(1 + BURST), "and the whole burst that followed it");
        check(Coalescing_Wire::wakeups() - before == 1, "having been woken once for all of it");

        endpoint.stop();
        reader.join();

        check(nic.statistics().rx_packets == 1 + BURST, "every frame of it counted in");

        nic.stop();
    }
}

// ---------------------------------------------------------------------------
// Ordinary memory stays in its process. Threads of one process share it; two
// processes only share what is mapped into both, which is why the local bus is
// a shared segment and its semaphores are created shared. That difference
// decides which primitive is correct, so it gets a test rather than a paragraph.
void private_memory_does_not_cross_a_process_boundary() {
    unsigned int private_counter = 0;

    void *shared = mmap(nullptr, sizeof(unsigned int), PROT_READ | PROT_WRITE,
                        MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    check(shared != MAP_FAILED, "a page mapped shared is what crossing a process takes");
    unsigned int *shared_counter = static_cast<unsigned int *>(shared);
    *shared_counter = 0;

    pid_t child = fork();
    check(child >= 0, "the fork that stands in for two components of a vehicle");
    if (child == 0) {
        ++private_counter;
        ++*shared_counter;
        _exit(0);  // never exit(): the parent's static destructors are not the child's to run
    }
    int status = 0;
    waitpid(child, &status, 0);

    check(private_counter == 0,
          "what the child wrote to ordinary memory is invisible to the parent");
    check(*shared_counter == 1, "and only a shared mapping carries it across");

    munmap(shared, sizeof(unsigned int));
}

// ---------------------------------------------------------------------------
// The local bus, between real processes. Each test forks the components it
// needs; a child reports through its exit status, since its checks run in a copy
// of this process. alarm() bounds every process in these tests, the parent
// included, so a bus that blocks where it should not fails the build instead of
// hanging it.

struct Numbered {
    std::uint8_t producer;
    std::uint32_t seq;
    std::uint8_t filler[1400];
} __attribute__((packed));

Numbered numbered(std::uint8_t producer, std::uint32_t seq) {
    Numbered frame;
    frame.producer = producer;
    frame.seq = seq;
    std::memset(frame.filler, static_cast<int>(producer * 31 + seq), sizeof(frame.filler));
    return frame;
}

bool intact(const Numbered &frame) {
    for (std::uint8_t byte : frame.filler) {
        if (byte != static_cast<std::uint8_t>(frame.producer * 31 + frame.seq)) {
            return false;
        }
    }
    return true;
}

// One bus per test, so a test that fails and leaves its bus behind cannot hand a
// stale one to the next.
key_t bus_key(int test) {
    return getpid() * 16 + test;
}

bool bus_is_gone(key_t key) {
    return semget(key, 1, 0600) == -1 && shmget(key, 0, 0600) == -1;
}

bool exited_cleanly(pid_t child) {
    int status = 0;
    waitpid(child, &status, 0);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

bool say(int pipe_end, unsigned int count = 1) {
    for (unsigned int i = 0; i < count; ++i) {
        if (write(pipe_end, "x", 1) != 1) {
            return false;
        }
    }
    return true;
}

bool wait_for(int pipe_end, unsigned int count = 1) {
    char byte;
    for (unsigned int i = 0; i < count; ++i) {
        if (read(pipe_end, &byte, 1) != 1) {
            return false;
        }
    }
    return true;
}

// Reads `count` frames the way the NIC's thread does, waking on arrival.
bool receive_in_order(Local_Bus *bus, std::uint32_t first, std::uint32_t count) {
    bool in_order = true;
    for (std::uint32_t seq = first; seq < first + count; ++seq) {
        bus->arrival().p();
        Numbered frame;
        in_order &= bus->consume(&frame) == sizeof(frame) && frame.seq == seq && intact(frame);
    }
    return in_order;
}

// Two components woken by the frames a third one sends, which only works if the
// semaphores in the segment are shared between processes. Created private, the
// post happens in the sender's futex and the readers never wake.
void the_local_bus_carries_frames_between_processes() {
    alarm(20);
    const key_t key = bus_key(1);
    const unsigned int READERS = 2;
    int joined[2];
    check(pipe(joined) == 0, "a pipe for the readers to say they joined");

    {
        Local_Bus bus(key);
        pid_t reader[READERS];
        for (pid_t &child : reader) {
            child = fork();
            if (child == 0) {
                alarm(10);
                bool ok;
                {
                    Local_Bus mine(key);
                    ok = say(joined[1]) && receive_in_order(&mine, 0, Local_Bus::CAPACITY);
                }
                _exit(ok ? 0 : 1);
            }
        }
        close(joined[1]);
        check(wait_for(joined[0], READERS), "both readers joined");

        bool accepted = true;
        for (std::uint32_t seq = 0; seq < Local_Bus::CAPACITY; ++seq) {
            Numbered frame = numbered(0, seq);
            accepted &= bus.produce(&frame, sizeof(frame));
        }
        check(accepted, "every frame fits while the readers keep up");
        for (pid_t child : reader) {
            check(exited_cleanly(child), "each reader woke for every frame and got them in order");
        }
    }

    check(bus_is_gone(key), "and the last one to leave removes the bus, so no run leaks it");
    close(joined[0]);
    alarm(0);
}

// A reader that stops reading must not stall the sender, nor cost the readers
// that keep up. Its mailbox fills and the next frame is refused for it alone:
// the sender is told, and the other reader still gets that frame. With a single
// ring for everybody, the stopped reader would hold back the active one too.
void a_full_mailbox_only_costs_its_own_reader() {
    alarm(20);
    const key_t key = bus_key(2);
    int joined[2];
    int active_done[2];
    int release[2];
    check(pipe(joined) == 0 && pipe(active_done) == 0 && pipe(release) == 0,
          "pipes to hold the readers back");

    Local_Bus bus(key);
    pid_t stopped = fork();
    if (stopped == 0) {
        alarm(10);
        bool ok;
        {
            Local_Bus mine(key);
            ok = say(joined[1]) && wait_for(release[0]);
            std::uint32_t count = 0;
            Numbered frame;
            while (mine.consume(&frame) > 0) {
                ok &= frame.seq == count++ && intact(frame);
            }
            ok &= count == Local_Bus::CAPACITY;
        }
        _exit(ok ? 0 : 1);
    }
    pid_t active = fork();
    if (active == 0) {
        alarm(10);
        bool ok;
        {
            Local_Bus mine(key);
            ok = say(joined[1]) && receive_in_order(&mine, 0, Local_Bus::CAPACITY) &&
                 say(active_done[1]) && receive_in_order(&mine, Local_Bus::CAPACITY, 1);
        }
        _exit(ok ? 0 : 1);
    }
    close(joined[1]);
    close(active_done[1]);
    check(wait_for(joined[0], 2), "both readers joined");

    bool accepted = true;
    for (std::uint32_t seq = 0; seq < Local_Bus::CAPACITY; ++seq) {
        Numbered frame = numbered(0, seq);
        accepted &= bus.produce(&frame, sizeof(frame));
    }
    check(accepted, "a mailbox takes as many frames as it has slots");
    check(wait_for(active_done[0]), "the active reader took them all");

    Numbered extra = numbered(0, Local_Bus::CAPACITY);
    check(!bus.produce(&extra, sizeof(extra)), "the next one is refused, without waiting");
    check(exited_cleanly(active), "yet the reader that keeps up still gets it");

    check(say(release[1]), "the stopped reader is let go");
    check(exited_cleanly(stopped), "and finds exactly what fit, in order, and nothing else");
    for (int end : {joined[0], active_done[0], release[0], release[1]}) {
        close(end);
    }
    alarm(0);
}

// Several processes writing into one mailbox at the same moment. The lock
// around head and tail is what keeps two of them from taking the same slot;
// without it frames get overwritten and this count comes up short.
void producers_in_parallel_do_not_corrupt_a_mailbox() {
    alarm(20);
    const key_t key = bus_key(3);
    const unsigned int PRODUCERS = 4;
    const unsigned int EACH = Local_Bus::CAPACITY / PRODUCERS;
    int joined[2];
    int go[2];
    check(pipe(joined) == 0 && pipe(go) == 0, "pipes to start the producers together");

    Local_Bus bus(key);
    pid_t producer[PRODUCERS];
    for (unsigned int id = 0; id < PRODUCERS; ++id) {
        producer[id] = fork();
        if (producer[id] == 0) {
            alarm(10);
            bool ok;
            {
                Local_Bus mine(key);
                ok = say(joined[1]) && wait_for(go[0]);
                for (std::uint32_t seq = 0; seq < EACH; ++seq) {
                    Numbered frame = numbered(static_cast<std::uint8_t>(id), seq);
                    ok &= mine.produce(&frame, sizeof(frame));
                }
            }
            _exit(ok ? 0 : 1);
        }
    }
    close(joined[1]);
    check(wait_for(joined[0], PRODUCERS), "every producer joined");
    check(say(go[1], PRODUCERS), "the producers are let go together");
    for (pid_t child : producer) {
        check(exited_cleanly(child), "every producer had its frames accepted");
    }

    std::uint32_t next[PRODUCERS] = {};
    unsigned int total = 0;
    bool in_order = true;
    Numbered frame;
    while (bus.consume(&frame) > 0) {
        in_order &= frame.producer < PRODUCERS && frame.seq == next[frame.producer]++ &&
                    intact(frame);
        ++total;
    }
    check(total == PRODUCERS * EACH, "every frame written arrives, none lost to a race");
    check(in_order, "each one whole, and in the order its producer wrote them");
    for (int end : {joined[0], go[0], go[1]}) {
        close(end);
    }
    alarm(0);
}

// Exhaustion under load: three processes send as fast as they can to a reader
// that is alive and reading, just slower than all of them together. Its mailbox
// fills over and over. What has to hold: the senders are told and never wait,
// and what the reader does get is whole, in each sender's order, never twice.
// Each sender ends with a marker it resends until it goes through, so the reader
// knows when to stop without anyone sleeping.
void a_mailbox_under_load_refuses_without_blocking_or_corrupting() {
    alarm(30);
    const key_t key = bus_key(12);
    // Every other member of a full bus, each sending four times what the
    // reader's mailbox holds, so the mailbox fills however fast the reader is.
    const unsigned int PRODUCERS = Local_Bus::MEMBERS - 1;
    const std::uint32_t EACH = Local_Bus::CAPACITY * 4;
    const std::uint32_t LAST = EACH;
    int joined[2];
    int go[2];
    int filled[2];
    int refusals[2];
    check(pipe(joined) == 0 && pipe(go) == 0 && pipe(filled) == 0 && pipe(refusals) == 0,
          "pipes to start the senders and collect their refusals");

    Local_Bus reader(key);
    pid_t producer[PRODUCERS];
    for (unsigned int id = 0; id < PRODUCERS; ++id) {
        producer[id] = fork();
        if (producer[id] == 0) {
            alarm(20);
            unsigned int refused = 0;
            bool ok;
            {
                Local_Bus mine(key);
                ok = say(joined[1]) && wait_for(go[0]);
                Numbered drop;
                for (std::uint32_t seq = 0; seq <= LAST; ++seq) {
                    Numbered frame = numbered(static_cast<std::uint8_t>(id), seq);
                    while (!mine.produce(&frame, sizeof(frame))) {
                        if (refused++ == 0) {
                            ok &= say(filled[1]);
                        }
                        if (seq != LAST) {
                            break;
                        }
                        while (mine.consume(&drop) > 0) {
                        }
                    }
                    while (mine.consume(&drop) > 0) {
                    }
                }
            }
            ok &= write(refusals[1], &refused, sizeof(refused)) == sizeof(refused);
            _exit(ok ? 0 : 1);
        }
    }
    close(joined[1]);
    close(filled[1]);
    close(refusals[1]);
    check(wait_for(joined[0], PRODUCERS), "every sender joined");
    check(say(go[1], PRODUCERS), "the senders are let go together");
    // The reader holds off until the mailbox has refused every sender, so the
    // mailbox surely fills, however fast this machine would have emptied it.
    check(wait_for(filled[0], PRODUCERS), "every sender found the mailbox full and was told");

    std::uint32_t next[PRODUCERS] = {};
    bool finished[PRODUCERS] = {};
    unsigned int done = 0;
    unsigned int received = 0;
    bool in_order = true;
    while (done < PRODUCERS) {
        reader.arrival().p();
        Numbered frame;
        while (reader.consume(&frame) > 0) {
            if (frame.producer >= PRODUCERS || !intact(frame)) {
                in_order = false;
                continue;
            }
            if (frame.seq == LAST) {
                done += finished[frame.producer] ? 0 : 1;
                finished[frame.producer] = true;
                continue;
            }
            in_order &= frame.seq >= next[frame.producer];
            next[frame.producer] = frame.seq + 1;
            ++received;
        }
    }

    unsigned int refused_total = 0;
    for (unsigned int id = 0; id < PRODUCERS; ++id) {
        unsigned int refused = 0;
        check(read(refusals[0], &refused, sizeof(refused)) == sizeof(refused),
              "a sender reported its refusals");
        refused_total += refused;
    }
    for (pid_t child : producer) {
        check(exited_cleanly(child), "no sender ever waited on the reader");
    }
    check(refused_total > 0, "the mailbox did fill, and the senders were told");
    check(received > Local_Bus::CAPACITY, "while the reader kept taking frames out");
    check(in_order, "every frame it got whole, in its sender's order, and none twice");
    for (int end : {joined[0], go[0], go[1], filled[0], refusals[0]}) {
        close(end);
    }
    alarm(0);
}

// Nobody builds the bus in advance here: the components start at the same
// moment and race to create it. Exactly one wins the IPC_EXCL semaphore, the
// rest wait for it, and all of them end up on the same segment, which is what
// each hearing every other one proves. Two separate buses would leave them deaf
// to each other.
void processes_that_start_together_find_one_bus() {
    alarm(20);
    const key_t key = bus_key(4);
    const unsigned int COMPONENTS = 5;
    int go[2];
    int joined[2];
    int talk[2];
    check(pipe(go) == 0 && pipe(joined) == 0 && pipe(talk) == 0,
          "pipes to start the components together");

    pid_t component[COMPONENTS];
    for (unsigned int id = 0; id < COMPONENTS; ++id) {
        component[id] = fork();
        if (component[id] == 0) {
            alarm(10);
            bool ok = wait_for(go[0]);
            {
                Local_Bus mine(key);
                ok &= say(joined[1]) && wait_for(talk[0]);
                Numbered hello = numbered(static_cast<std::uint8_t>(id), 0);
                ok &= mine.produce(&hello, sizeof(hello));
                bool heard[COMPONENTS] = {};
                for (unsigned int other = 1; other < COMPONENTS; ++other) {
                    mine.arrival().p();
                    Numbered frame;
                    ok &= mine.consume(&frame) == sizeof(frame) && frame.producer < COMPONENTS &&
                          frame.producer != id && !heard[frame.producer] && intact(frame);
                    heard[frame.producer % COMPONENTS] = true;
                }
                ok &= say(joined[1]) && wait_for(talk[0]);
            }
            _exit(ok ? 0 : 1);
        }
    }
    close(joined[1]);
    check(say(go[1], COMPONENTS), "the components are let go together");
    check(wait_for(joined[0], COMPONENTS), "every component joined");
    check(say(talk[1], COMPONENTS), "and they all talk");
    check(wait_for(joined[0], COMPONENTS), "every component heard the others");
    check(say(talk[1], COMPONENTS), "and they all leave");
    for (pid_t child : component) {
        check(exited_cleanly(child), "each one heard every other one, so there was a single bus");
    }
    check(bus_is_gone(key), "which the last to leave removed");
    for (int end : {go[0], go[1], joined[0], talk[0], talk[1]}) {
        close(end);
    }
    alarm(0);
}

// The premise of the drain, on the kernel and not on a model of it. A socket
// in O_ASYNC raises SIGIO when data arrives, and signal(7) says a standard
// signal does not queue. With SIGIO blocked while a burst lands, which is what
// happens whenever frames arrive faster than the handler runs, the kernel marks
// it pending once: many datagrams, one signal. The same writes spaced out, the
// handler free to run between them, raise one signal each. Any socket shows it;
// a Unix datagram pair needs no root, unlike AF_PACKET.
volatile sig_atomic_t sigio_raised;

void count_sigio(int) {
    sigio_raised = sigio_raised + 1;
}

void a_burst_on_a_real_socket_raises_one_sigio() {
    const int BURST = 100;
    int pair[2];
    check(socketpair(AF_UNIX, SOCK_DGRAM, 0, pair) == 0, "a pair of datagram sockets");

    struct sigaction action = {};
    struct sigaction previous = {};
    action.sa_handler = &count_sigio;
    sigemptyset(&action.sa_mask);
    sigaction(SIGIO, &action, &previous);
    fcntl(pair[1], F_SETOWN, getpid());
    fcntl(pair[1], F_SETFL, fcntl(pair[1], F_GETFL) | O_ASYNC | O_NONBLOCK);

    sigset_t io;
    sigemptyset(&io);
    sigaddset(&io, SIGIO);
    sigio_raised = 0;
    sigprocmask(SIG_BLOCK, &io, nullptr);
    bool written = true;
    for (int i = 0; i < BURST; ++i) {
        written &= write(pair[0], "x", 1) == 1;
    }
    sigprocmask(SIG_UNBLOCK, &io, nullptr);
    int queued = 0;
    char byte;
    while (recv(pair[1], &byte, 1, 0) == 1) {
        ++queued;
    }
    check(written && queued == BURST, "the whole burst is in the socket");
    check(sigio_raised == 1, "behind a single SIGIO");

    sigio_raised = 0;
    for (int i = 0; i < BURST; ++i) {
        written &= write(pair[0], "x", 1) == 1;
        while (recv(pair[1], &byte, 1, 0) == 1) {
        }
    }
    check(written && sigio_raised == BURST, "while the same writes spaced out raise one each");

    close(pair[0]);
    close(pair[1]);
    sigaction(SIGIO, &previous, nullptr);
}

// A signal the process catches interrupts semop, which the kernel never
// restarts, and the gateway's process catches SIGIO on every frame from the
// wire. Here the registry is held so
// the joiner blocks, and the kernel's own count of waiters says when it has.
// Then it takes a signal. A signal is handled on the way out of the interrupted
// call, so once the handler has written to the pipe, semop has already failed
// with EINTR; only then is the registry let go. The joiner has to go back to
// waiting and join, not give up.
int signal_seen;

void on_signal(int) {
    int saved = errno;
    ssize_t written = write(signal_seen, "s", 1);
    (void)written;
    errno = saved;
}

void a_signal_while_joining_does_not_break_the_join() {
    alarm(20);
    const key_t key = bus_key(11);
    int seen[2];
    check(pipe(seen) == 0, "a pipe for the handler to say it ran");
    Local_Bus bus(key);
    int registry = semget(key, 1, 0600);
    sembuf hold = {0, -1, 0};
    check(registry != -1 && semop(registry, &hold, 1) == 0, "the test holds the registry");

    pid_t joiner = fork();
    if (joiner == 0) {
        alarm(10);
        signal_seen = seen[1];
        struct sigaction action = {};
        action.sa_handler = &on_signal;
        sigemptyset(&action.sa_mask);
        sigaction(SIGUSR1, &action, nullptr);
        bool joined = false;
        try {
            Local_Bus mine(key);
            joined = true;
        } catch (const std::runtime_error &) {
        }
        _exit(joined ? 0 : 1);
    }

    while (semctl(registry, 0, GETNCNT) != 1) {
        sched_yield();
    }
    kill(joiner, SIGUSR1);
    check(wait_for(seen[0]), "the joiner took the signal while blocked");
    sembuf release = {0, 1, 0};
    semop(registry, &release, 1);
    check(exited_cleanly(joiner), "and still joins once the registry is free");
    close(seen[0]);
    close(seen[1]);
    alarm(0);
}

// A mailbox nobody holds, never taken or already given up, is not written to.
// Otherwise it would fill with frames nobody reads and make every send report a
// refusal.
void a_mailbox_nobody_holds_is_skipped() {
    alarm(20);
    const key_t key = bus_key(5);
    Local_Bus bus(key);
    pid_t leaver = fork();
    if (leaver == 0) {
        { Local_Bus mine(key); }
        _exit(0);
    }
    check(exited_cleanly(leaver), "a component joins and leaves");

    bool accepted = true;
    for (std::uint32_t seq = 0; seq <= Local_Bus::CAPACITY; ++seq) {
        Numbered frame = numbered(0, seq);
        accepted &= bus.produce(&frame, sizeof(frame));
    }
    check(accepted, "sending more than a mailbox holds is never refused when nobody else is on");
    alarm(0);
}

// Every mailbox is handed out once, so the bus holds a fixed number of members.
// One past it is refused with an error instead of writing past the array.
void a_bus_takes_at_most_its_members() {
    alarm(20);
    const key_t key = bus_key(6);
    std::vector<std::unique_ptr<Local_Bus>> members;
    for (unsigned int i = 0; i < Local_Bus::MEMBERS; ++i) {
        members.push_back(std::make_unique<Local_Bus>(key));
    }
    bool refused = false;
    try {
        Local_Bus extra(key);
    } catch (const std::runtime_error &) {
        refused = true;
    }
    check(refused, "the bus refuses a member past the ones it has room for");
    members.clear();
    check(bus_is_gone(key), "and goes away with the last of them");
    alarm(0);
}

// ---------------------------------------------------------------------------
// The whole stack over the real Shared_Engine, between two processes, the way
// two components of one vehicle talk: NIC, Protocol and Communicator on both
// sides and nothing but shared memory between them.

key_t shared_stack_key;

// The real bus, with the host's clock in place of the driver. No PTP runs here,
// so the bus starts open.
class Test_Shared_Engine : public Shared_Engine, protected Host_Clock {
 protected:
    Test_Shared_Engine() : Shared_Engine(shared_stack_key, Ethernet::Address(0x02, 0, 0, 0, 0, 0x31)) {
        synchronized();
    }
    using Host_Clock::adjust_clock;
    using Host_Clock::clock_now;
    using Host_Clock::kernel_time;
    using Host_Clock::position;
};

// Named outside the class: inside it, Test_Shared_Engine would find the NIC's
// private base rather than this type.
typedef NIC<Test_Shared_Engine> Shared_NIC_Base;

class Shared_NIC : public Shared_NIC_Base {
 public:
    using Shared_NIC_Base::start;
    using Shared_NIC_Base::stop;
};

class Shared_Channel : public Protocol<Shared_NIC> {
 public:
    explicit Shared_Channel(Shared_NIC *nic) : Protocol<Shared_NIC>(nic) {
    }
};

typedef Communicator<Shared_Channel> Shared_Endpoint;

// The real bus with its gate, which nothing here opens on its own.
class Gated_Engine : public Shared_Engine, protected Host_Clock {
 protected:
    Gated_Engine() : Shared_Engine(shared_stack_key, Ethernet::Address(0x02, 0, 0, 0, 0, 0x32)) {
    }
    using Host_Clock::adjust_clock;
    using Host_Clock::clock_now;
    using Host_Clock::kernel_time;
    using Host_Clock::position;
};

typedef NIC<Gated_Engine> Gated_NIC_Base;

class Gated_NIC : public Gated_NIC_Base {
 public:
    using Gated_NIC_Base::start;
    using Gated_NIC_Base::stop;
};

class Gated_Channel : public Protocol<Gated_NIC> {
 public:
    explicit Gated_Channel(Gated_NIC *nic) : Protocol<Gated_NIC>(nic) {
    }
};

typedef Communicator<Gated_Channel> Gated_Endpoint;

void the_whole_stack_runs_over_shared_memory_between_processes() {
    alarm(20);
    shared_stack_key = bus_key(7);
    int joined[2];
    check(pipe(joined) == 0, "a pipe for the second component to say it joined");

    pid_t other = fork();
    if (other == 0) {
        alarm(10);
        bool ok;
        {
            Shared_NIC nic;
            Shared_Channel channel(&nic);
            nic.start();
            Shared_Endpoint ecu(&channel, Shared_Channel::Address(nic.address(), PORT_B));
            ok = say(joined[1]);

            Message question;
            ok &= ecu.receive(&question) && question.size() == sizeof(Exchange) &&
                  question.origin().port == PORT_A;
            Exchange answer = {ANSWER, 1};
            Message reply(&answer, sizeof(answer));
            ok &= ecu.send(&reply);
            nic.stop();
        }
        _exit(ok ? 0 : 1);
    }

    {
        Shared_NIC nic;
        Shared_Channel channel(&nic);
        nic.start();
        Shared_Endpoint sensor(&channel, Shared_Channel::Address(nic.address(), PORT_A));
        close(joined[1]);
        check(wait_for(joined[0]), "the second component joined");

        Exchange ask = {ASK, 1};
        Message question(&ask, sizeof(ask));
        check(sensor.send(&question), "the first component sends through shared memory");

        Message answer;
        check(sensor.receive(&answer), "and gets the answer back through it");
        Exchange got = {};
        std::memcpy(&got, answer.data(), sizeof(got));
        check(got.kind == ANSWER && answer.origin().port == PORT_B &&
                      answer.origin().paddr == nic.address(),
              "from the port that answered, on this same vehicle");
        check(exited_cleanly(other), "the second component got the question, with its origin");
        nic.stop();
    }
    check(bus_is_gone(shared_stack_key), "and the bus goes away with them");
    close(joined[0]);
    alarm(0);
}

// ---------------------------------------------------------------------------
// The gateway. In the library it is the process whose end-point holds the RCU's
// address, which makes its Protocol bring up an external interface; here it is
// the same, over test media: a local NIC on the vehicle bus and an external NIC
// on a stand-in for the socket. The routing between the two lives in the
// Protocol, so these tests build a gateway exactly as the library does and
// drive the Protocol through it.
//
// Test_Wire is that stand-in: a NIC engine like the real NIC<Engine>. It records
// what the gateway sends out and lets a test inject frames as if they came from
// another vehicle, posting the arrival its receive thread sleeps on the way
// SIGIO does for the socket.
class Test_Wire {
 protected:
    Test_Wire() {
        std::lock_guard<std::mutex> lock(guard());
        state().arrival = &_arrival;
    }
    ~Test_Wire() {
        std::lock_guard<std::mutex> lock(guard());
        if (state().arrival == &_arrival) {
            state().arrival = nullptr;
        }
    }

    // The gateway's PTP asks for the time on its own, and with no master here
    // it keeps asking. These tests watch the routing, so the wire records only
    // what is not clock exchange.
    int send(const void *frame, unsigned int size) {
        const unsigned char *bytes = static_cast<const unsigned char *>(frame);
        Channel::Header header;
        std::memcpy(&header, bytes + sizeof(Ethernet::Header), sizeof(header));
        if (header.to() == Channel::PORT_PTP) {
            return static_cast<int>(size);
        }
        {
            std::lock_guard<std::mutex> lock(guard());
            state().sent.emplace_back(bytes, bytes + size);
        }
        state().progressed.notify_all();
        return static_cast<int>(size);
    }

    int receive(void *frame, unsigned int) {
        std::lock_guard<std::mutex> lock(guard());
        if (state().inbox.empty()) {
            return 0;
        }
        std::vector<unsigned char> first = std::move(state().inbox.front());
        state().inbox.pop_front();
        std::memcpy(frame, first.data(), first.size());
        return static_cast<int>(first.size());
    }

    const Ethernet::Address &address() const {
        static const Ethernet::Address own(0x02, 0, 0, 0, 0, 0x41);
        return own;
    }

    void wait_event() {
        _arrival.p();
    }
    void signal_event() {
        _arrival.v();
    }

 public:
    // What SIGIO does for the real socket: the frames are there, post arrival.
    // Once for the whole burst, because a signal does not queue.
    static void inject(const void *frame, unsigned int size, unsigned int copies = 1) {
        const unsigned char *bytes = static_cast<const unsigned char *>(frame);
        Semaphore *arrival = nullptr;
        {
            std::lock_guard<std::mutex> lock(guard());
            for (unsigned int i = 0; i < copies; ++i) {
                state().inbox.emplace_back(bytes, bytes + size);
            }
            arrival = state().arrival;
        }
        if (arrival != nullptr) {
            arrival->v();
        }
    }

    static std::vector<std::vector<unsigned char>> sent() {
        std::lock_guard<std::mutex> lock(guard());
        return state().sent;
    }

    // Blocks until at least this many frames have left, so a test never races
    // the gateway's receive thread.
    static bool went_out(unsigned int frames) {
        std::unique_lock<std::mutex> lock(guard());
        return state().progressed.wait_for(lock, std::chrono::seconds(10),
                                           [frames] { return state().sent.size() >= frames; });
    }

    // The recorded state is shared and static, so each test starts it clean.
    static void reset() {
        std::lock_guard<std::mutex> lock(guard());
        state().inbox.clear();
        state().sent.clear();
    }

 private:
    struct State {
        Semaphore *arrival = nullptr;
        std::deque<std::vector<unsigned char>> inbox;
        std::vector<std::vector<unsigned char>> sent;
        std::condition_variable progressed;
    };

    static State &state() {
        static State shared;
        return shared;
    }
    static std::mutex &guard() {
        static std::mutex lock;
        return lock;
    }

    Semaphore _arrival{0};
};

// The vehicle every gateway test shares: one bus, one MAC the whole vehicle
// answers to. The key is set per test so each runs on a bus of its own.
key_t vehicle_key;
const Ethernet::Address VEHICLE_MAC(0x02, 0, 0, 0, 0, 0x41);

// A component of the vehicle, with the real stack over the shared bus. The tag
// gives each its own Protocol statics, as the bus engine does for its NIC.
template <int COMPONENT>
class Sibling_Engine : public Shared_Engine, protected Host_Clock {
 protected:
    Sibling_Engine() : Shared_Engine(vehicle_key, VEHICLE_MAC) {
    }
    using Host_Clock::adjust_clock;
    using Host_Clock::clock_now;
    using Host_Clock::kernel_time;
    using Host_Clock::position;
};

template <int COMPONENT>
class Sibling_NIC : public NIC<Sibling_Engine<COMPONENT>> {
 public:
    using NIC<Sibling_Engine<COMPONENT>>::start;
    using NIC<Sibling_Engine<COMPONENT>>::stop;
};

template <int COMPONENT>
class Sibling_Channel : public Protocol<Sibling_NIC<COMPONENT>> {
 public:
    explicit Sibling_Channel(Sibling_NIC<COMPONENT> *nic) : Protocol<Sibling_NIC<COMPONENT>>(nic) {
    }
};

// The gateway's own media: a local NIC on the vehicle bus and the external NIC
// on the wire stand-in. The tag keeps each test's gateway Protocol statics apart.
// The gateway's PTP has no master to answer it here, so the vehicle's gate is
// opened by hand, as the PTP would once synchronised.
template <int TAG>
class Gateway_Local_Engine : public Shared_Engine, protected Host_Clock {
 protected:
    Gateway_Local_Engine() : Shared_Engine(vehicle_key, VEHICLE_MAC) {
        synchronized();
    }
    using Host_Clock::adjust_clock;
    using Host_Clock::clock_now;
    using Host_Clock::kernel_time;
    using Host_Clock::position;
};

template <int TAG>
class Gateway_Local_NIC : public NIC<Gateway_Local_Engine<TAG>> {
 public:
    using NIC<Gateway_Local_Engine<TAG>>::start;
    using NIC<Gateway_Local_Engine<TAG>>::stop;
};

class Gateway_External_NIC : public NIC<Test_Wire> {
 public:
    using NIC::start;
    using NIC::stop;
};

template <int TAG>
class Gateway_Channel : public Protocol<Gateway_Local_NIC<TAG>, Gateway_External_NIC> {
 public:
    explicit Gateway_Channel(Gateway_Local_NIC<TAG> *nic)
            : Protocol<Gateway_Local_NIC<TAG>, Gateway_External_NIC>(nic) {
    }
};

// A gateway built the way the library builds one: the same stack as any
// component, whose end-point takes the RCU's address. That address is what makes
// the Protocol bring up the external interface and start bridging; the end-point
// going away takes the interface down again, before the receive thread stops.
template <int TAG>
class Test_Gateway {
 public:
    typedef Gateway_Channel<TAG> Channel;

    Test_Gateway() : _channel(&_local) {
        _local.start();
        _rcu.reset(new Communicator<Channel>(
                &_channel, typename Channel::Address(VEHICLE_MAC, Channel::PORT_RCU)));
    }
    ~Test_Gateway() {
        _rcu.reset();
        _local.stop();
    }
    Test_Gateway(const Test_Gateway &) = delete;
    Test_Gateway &operator=(const Test_Gateway &) = delete;

 private:
    Gateway_Local_NIC<TAG> _local;
    Channel _channel;
    std::unique_ptr<Communicator<Channel>> _rcu;
};

void the_gateway_keeps_local_frames_in_and_carries_the_rest() {
    alarm(20);
    vehicle_key = bus_key(8);
    Test_Wire::reset();
    {
        Test_Gateway<8> gateway;

        Sibling_NIC<8> comp_nic;
        Sibling_Channel<8> comp_channel(&comp_nic);
        comp_nic.start();
        Communicator<Sibling_Channel<8>> component(
                &comp_channel, Sibling_Channel<8>::Address(VEHICLE_MAC, PORT_A));

        const Sibling_Channel<8>::Address from(VEHICLE_MAC, PORT_A);

        // A frame for this vehicle, then a broadcast. The bus is first in first
        // out, so by the time the broadcast is on the wire the local one has
        // already been handled, and its absence from the wire is final.
        const char inside = 'L';
        Sibling_Channel<8>::send(from, Sibling_Channel<8>::Address(VEHICLE_MAC, PORT_B), &inside, 1);
        const char everyone = 'B';
        Sibling_Channel<8>::send(from, Sibling_Channel<8>::Address::BROADCAST, &everyone, 1);

        check(Test_Wire::went_out(1), "the broadcast reaches the wire");
        std::vector<std::vector<unsigned char>> wire = Test_Wire::sent();
        const unsigned int letter_at =
                sizeof(Ethernet::Header) + sizeof(Sibling_Channel<8>::Header);
        check(wire.size() == 1 && wire[0][letter_at] == 'B',
              "and it alone: the frame for this vehicle never leaves it");

        // A frame from another vehicle has to reach the component through the bus.
        const Ethernet::Address other(0x02, 0, 0, 0, 0, 0x42);
        Ethernet::Frame incoming = {};
        Exchange payload = {ANSWER, 0};
        unsigned int size = lay_out(&incoming, Sibling_Channel<8>::PROTO, PORT_B, PORT_A, payload);
        incoming.header.src = other;
        Test_Wire::inject(&incoming, size);

        Message from_outside;
        check(component.receive(&from_outside) && from_outside.origin().port == PORT_B &&
                      from_outside.origin().paddr == other,
              "a frame from another vehicle reaches the component through the bus");
        comp_nic.stop();
    }
    check(bus_is_gone(vehicle_key), "and the bus goes when the gateway and the component leave");
    alarm(0);
}

// A burst on the wire can reach the gateway as a single SIGIO. Each wake-up has
// to empty the socket: reading one frame per wake-up would strand the rest of
// the burst until more traffic happened to come.
void the_gateway_drains_a_burst_behind_one_notification() {
    alarm(20);
    vehicle_key = bus_key(9);
    Test_Wire::reset();
    const unsigned int BURST = 16;
    {
        Test_Gateway<9> gateway;

        Sibling_NIC<9> comp_nic;
        Sibling_Channel<9> comp_channel(&comp_nic);
        comp_nic.start();
        Communicator<Sibling_Channel<9>> component(
                &comp_channel, Sibling_Channel<9>::Address(VEHICLE_MAC, PORT_A));

        // A whole burst from the wire, behind a single arrival.
        Ethernet::Frame incoming = {};
        Exchange payload = {ANSWER, 0};
        unsigned int size = lay_out(&incoming, Sibling_Channel<9>::PROTO, PORT_B, PORT_A, payload);
        incoming.header.src = Ethernet::Address(0x02, 0, 0, 0, 0, 0x42);
        Test_Wire::inject(&incoming, size, BURST);

        bool all = true;
        for (unsigned int i = 0; i < BURST; ++i) {
            Message message;
            all &= component.receive(&message);
        }
        check(all, "every frame of the burst reaches the component, woken once");
        comp_nic.stop();
    }
    check(bus_is_gone(vehicle_key), "the bus goes when they leave");
    alarm(0);
}

// The domains of collision. Everything on the wire is broadcast, and the gateway
// keeps only the frames of the quadrant its vehicle is in, which it works out
// from the position each frame carries: a frame from another quadrant never
// reaches a component, until the vehicle drives there. What does reach it brings
// the sender's exact position, not just its quadrant.
void the_gateway_only_hears_its_own_quadrant() {
    alarm(20);
    vehicle_key = bus_key(14);
    Test_Wire::reset();
    place(250, 250);
    {
        Test_Gateway<14> gateway;

        Sibling_NIC<14> comp_nic;
        Sibling_Channel<14> comp_channel(&comp_nic);
        comp_nic.start();
        Communicator<Sibling_Channel<14>> component(
                &comp_channel, Sibling_Channel<14>::Address(VEHICLE_MAC, PORT_A));

        auto inject = [](std::uint32_t seq, Position peer) {
            Ethernet::Frame incoming = {};
            Exchange payload = {ANSWER, seq};
            unsigned int size =
                    lay_out(&incoming, Sibling_Channel<14>::PROTO, PORT_B, PORT_A, payload, peer);
            incoming.header.src = Ethernet::Address(0x02, 0, 0, 0, 0, 0x42);
            Test_Wire::inject(&incoming, size);
        };
        auto next = [&component](Exchange *got, Position *where) {
            Message message;
            bool ok = component.receive(&message);
            std::memcpy(got, message.data(), sizeof(*got));
            *where = message.origin().position;
            return ok;
        };

        // The wire is first in first out, so when the quadrant-1 frame arrives
        // the two before it have been handled, and dropped.
        inject(1, Position(750, 250));
        inject(2, Position(750, 750));
        inject(3, Position(100, 150));
        Exchange got = {};
        Position where;
        check(next(&got, &where) && got.seq == 3 && where == Position(100, 150),
              "of three frames on the wire, only the one from the vehicle's own quadrant arrives, "
              "with the position its sender was at");

        // Driving into another quadrant changes what is heard.
        place(800, 200);
        inject(4, Position(100, 150));
        inject(5, Position(600, 50));
        check(next(&got, &where) && got.seq == 5 && where == Position(600, 50),
              "and once the vehicle is in another one, it hears that one instead");

        // A position off the grid is in none of the four quadrants. Only the one
        // no vehicle can have, the central RSU's, is let through.
        inject(6, Position(1500, 1500));
        inject(7, Position());
        check(next(&got, &where) && got.seq == 7 && where == Position(),
              "a frame from off the grid is dropped, but one stamped with no position is not");
        comp_nic.stop();
    }
    place(250, 250);
    check(bus_is_gone(vehicle_key), "the bus goes when they leave");
    alarm(0);
}

// What a vehicle sends carries the cell it was at when it sent, whole, and not
// just the quadrant that cell is in: the Protocol stamps it from the GPS on every
// send, so one component sending from two places says two positions.
void the_position_a_vehicle_sends_is_the_one_it_is_at() {
    alarm(20);
    vehicle_key = bus_key(15);
    Test_Wire::reset();
    place(250, 250);
    {
        Test_Gateway<15> gateway;

        Sibling_NIC<15> comp_nic;
        Sibling_Channel<15> comp_channel(&comp_nic);
        comp_nic.start();
        Communicator<Sibling_Channel<15>> component(
                &comp_channel, Sibling_Channel<15>::Address(VEHICLE_MAC, PORT_A));

        const Sibling_Channel<15>::Address from(VEHICLE_MAC, PORT_A);
        const char reading = 'R';
        Sibling_Channel<15>::send(from, Sibling_Channel<15>::Address::BROADCAST, &reading, 1);
        place(620, 880);
        Sibling_Channel<15>::send(from, Sibling_Channel<15>::Address::BROADCAST, &reading, 1);

        // The gateway's PTP shares the wire, so the readings are told apart from
        // its requests by the port they were sent to.
        std::vector<Position> stamped;
        for (unsigned int tries = 0; tries < 500 && stamped.size() < 2; ++tries) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            stamped.clear();
            for (const std::vector<unsigned char> &frame : Test_Wire::sent()) {
                Sibling_Channel<15>::Header sent;
                std::memcpy(&sent, frame.data() + sizeof(Ethernet::Header), sizeof(sent));
                if (sent.to() == Sibling_Channel<15>::PORT_ANY) {
                    stamped.push_back(sent.position());
                }
            }
        }
        check(stamped.size() == 2 && stamped[0] == Position(250, 250) &&
                      stamped[1] == Position(620, 880),
              "each frame carries the cell the vehicle was at when it was sent");
        comp_nic.stop();
    }
    place(250, 250);
    check(bus_is_gone(vehicle_key), "the bus goes when they leave");
    alarm(0);
}

// One vehicle, whole: two components with the real stack over Shared_Engine and
// the gateway, over the wire stand-in. Everything the address table promises,
// end to end. A frame for this vehicle reaches the sibling and stays off the
// wire; a frame for another vehicle goes out and is not delivered here; a
// broadcast does both; and a frame from another vehicle comes in carrying its
// sender as the origin.
void a_vehicle_talks_inside_and_out_through_its_gateway() {
    alarm(20);
    vehicle_key = bus_key(10);
    Test_Wire::reset();
    {
        Test_Gateway<10> gateway;
        Sibling_NIC<1> sensor_nic;
        Sibling_Channel<1> sensor_channel(&sensor_nic);
        sensor_nic.start();
        Sibling_NIC<2> ecu_nic;
        Sibling_Channel<2> ecu_channel(&ecu_nic);
        ecu_nic.start();
        Communicator<Sibling_Channel<1>> sensor(&sensor_channel,
                                                Sibling_Channel<1>::Address(VEHICLE_MAC, PORT_A));
        Communicator<Sibling_Channel<2>> ecu(&ecu_channel,
                                             Sibling_Channel<2>::Address(VEHICLE_MAC, PORT_B));

        std::string heard;
        Ethernet::Address last_origin;
        Latch finished;
        std::thread reader([&] {
            Message message;
            while (ecu.receive(&message)) {
                char letter = *static_cast<const char *>(message.data());
                heard.push_back(letter);
                if (letter == 'W') {
                    last_origin = message.origin().paddr;
                    finished.arrive();
                    return;
                }
            }
        });

        // Only the end-point and the message, as an application has them. The
        // first names this vehicle, the second another one, the third nobody.
        const unsigned int before = static_cast<unsigned int>(Test_Wire::sent().size());
        const Ethernet::Address other(0x02, 0, 0, 0, 0, 0x42);
        auto send = [&sensor](const Ethernet::Address *paddr, unsigned short port, char letter) {
            Message message(&letter, 1);
            if (paddr != nullptr) {
                message.destination(*paddr, port);
            }
            check(sensor.send(&message), "the sensor sends");
        };
        send(&VEHICLE_MAC, PORT_B, 'I');
        send(&other, PORT_B, 'O');
        send(nullptr, 0, 'E');

        check(Test_Wire::went_out(before + 2), "two frames leave the vehicle");
        std::vector<std::vector<unsigned char>> wire = Test_Wire::sent();
        const unsigned int letter_at = sizeof(Ethernet::Header) + sizeof(Sibling_Channel<1>::Header);
        check(wire.size() == before + 2 && wire[before][letter_at] == 'O' &&
                      wire[before + 1][letter_at] == 'E',
              "the one for the other vehicle and the broadcast, never the one for this vehicle");

        Ethernet::Frame incoming = {};
        Exchange payload = {'W', 0};
        unsigned int size = lay_out(&incoming, Sibling_Channel<2>::PROTO, PORT_A, PORT_B, payload);
        incoming.header.src = other;
        Test_Wire::inject(&incoming, size);

        check(finished.reached(1), "the frame from the wire reaches the component");
        ecu.stop();
        reader.join();
        check(heard == "IEW",
              "which hears its sibling's local frame, the broadcast and the one from outside, and "
              "not the one meant for the other vehicle");
        check(last_origin == other, "the one from outside naming the vehicle that sent it");
        sensor.stop();
        sensor_nic.stop();
        ecu_nic.stop();
    }
    check(bus_is_gone(vehicle_key), "and the bus goes with the vehicle");
    alarm(0);
}

// ---------------------------------------------------------------------------
// A component publishes on one thread while answering on another, so its
// end-point is shared. This is that, under contention.
typedef Bus_NIC<0x14> Busy_NIC;
typedef Bus_Channel<0x14> Busy_Channel;
typedef Communicator<Busy_Channel> Busy_Endpoint;

typedef Bus_NIC<0x15> Listener_NIC;
typedef Bus_Channel<0x15> Listener_Channel;
typedef Communicator<Listener_Channel> Listener_Endpoint;

void several_application_threads_share_one_end_point() {
    const unsigned int THREADS = 8;
    const unsigned int PER_THREAD = 250;

    Listener_NIC listener_nic;
    Listener_Channel listener_channel(&listener_nic);
    listener_nic.start();
    Listener_Endpoint listener(&listener_channel,
                               Listener_Channel::Address(listener_nic.address(), PORT_B));

    Busy_NIC nic;
    Busy_Channel channel(&nic);
    nic.start();
    Busy_Endpoint endpoint(&channel, Busy_Channel::Address(nic.address(), PORT_A));

    Latch arrived;
    Counter malformed;
    std::thread reader([&] {
        Message message;
        while (listener.receive(&message)) {
            Exchange incoming;
            if (message.size() != sizeof(incoming) ) {
                malformed.increment();
                continue;
            }
            std::memcpy(&incoming, message.data(), sizeof(incoming));
            if (incoming.kind != ASK || incoming.seq >= THREADS * PER_THREAD) {
                malformed.increment();
                continue;
            }
            arrived.arrive();
        }
    });

    // Each thread holds at most one send buffer at a time, and there are fewer
    // threads than send buffers, so no send can find the pool empty.
    static_assert(THREADS < Traits<NIC<Bus_Engine<0x14>>>::SEND_BUFFERS,
                  "a buffer for every thread");
    Counter sent;
    std::vector<std::thread> senders;
    for (unsigned int id = 0; id < THREADS; ++id) {
        senders.emplace_back([&, id] {
            for (unsigned int i = 0; i < PER_THREAD; ++i) {
                Exchange question = {ASK, id * PER_THREAD + i};
                Message outgoing(&question, sizeof(question));
                if (endpoint.send(&outgoing)) {
                    sent.increment();
                }
            }
        });
    }
    for (std::thread &sender : senders) {
        sender.join();
    }

    check(sent.value() == THREADS * PER_THREAD, "every thread got all of its messages out");
    check(arrived.reached(THREADS * PER_THREAD), "and every one of them arrived");

    listener.stop();
    reader.join();

    check(malformed.value() == 0, "none of them interleaved into a corrupted payload");
    check(nic.statistics().tx_packets == THREADS * PER_THREAD,
          "and the NIC counted exactly the frames the threads sent between them");

    nic.stop();
    listener_nic.stop();
}

// The layout on the wire, read off the bus rather than out of the code that
// wrote it. The capture analyser decodes this same format, from these same
// declarations, so the two cannot drift apart.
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
    check(header.host() == Ethernet::Address::BROADCAST, "the packet is for every vehicle");
    check(header.from() == PORT_A, "the packet says which port asked");
    check(header.to() == Lone_Channel::PORT_ANY, "and that it is addressed to every port");
    check(header.size() == sizeof(reading), "and how many bytes of payload it carries");
    check(std::memcmp(wire.data() + sizeof(Ethernet::Header) + sizeof(header), reading,
                      sizeof(reading)) == 0,
          "with the payload the application handed over, unchanged");

    nic.stop();
}

// The table in protocol.h, one row at a time. One host sends to one component
// of the second host, to every component of it, to one of its own components,
// to all of its own, to that role on every host, and finally to everyone. The
// second host listens on two ports, so a frame for the other port shows up as a
// frame that should not have arrived. Each host's inbox is first in first out,
// so the order a receiver sees tells what reached it and what did not, without
// waiting for something that should not arrive. Siblings on the same host are
// processes, which this bus does not have; that half is the local bus's tests.
void an_address_reaches_exactly_what_it_names() {
    One_NIC one;
    One_Channel channel_one(&one);
    one.start();
    Two_NIC two;
    Two_Channel channel_two(&two);
    two.start();
    Lone_NIC lone;
    Lone_Channel channel_lone(&lone);
    lone.start();

    Two_Endpoint on_two(&channel_two, Two_Channel::Address(two.address(), PORT_B));
    Two_Endpoint other_port(&channel_two, Two_Channel::Address(two.address(), PORT_A));
    Lone_Endpoint on_lone(&channel_lone, Lone_Channel::Address(lone.address(), PORT_B));

    std::string heard_on_two;
    std::string heard_on_other_port;
    std::string heard_on_lone;
    Latch finished;
    auto listen = [&finished](auto *end_point, std::string *heard) {
        Message message;
        while (end_point->receive(&message)) {
            char letter = *static_cast<const char *>(message.data());
            heard->push_back(letter);
            if (letter == 'E') {
                finished.arrive();
                return;
            }
        }
    };
    std::thread reader_two(listen, &on_two, &heard_on_two);
    std::thread reader_other_port(listen, &other_port, &heard_on_other_port);
    std::thread reader_lone(listen, &on_lone, &heard_on_lone);

    // Through the API, as an application would: the destination rides in the
    // message, and the end-point hands it to the protocol.
    One_Endpoint sender(&channel_one, One_Channel::Address(one.address(), PORT_A));
    auto send = [&](const One_Channel::Address &to, char letter) {
        Message message(&letter, 1);
        message.destination(to.paddr(), to.port());
        check(sender.send(&message), "the end-point sends");
        return Test_Bus::last();
    };
    auto link_destination = [](const std::vector<unsigned char> &wire) {
        Ethernet::Header header;
        std::memcpy(&header, wire.data(), sizeof(header));
        return header.dst;
    };

    std::vector<unsigned char> unicast =
            send(One_Channel::Address(two.address(), PORT_B), 'U');
    check(link_destination(unicast) == Ethernet::Address::BROADCAST,
          "a frame for one other vehicle still goes out as a link-layer broadcast");
    std::vector<unsigned char> whole =
            send(One_Channel::Address(two.address(), One_Channel::PORT_ANY), 'A');
    check(link_destination(whole) == Ethernet::Address::BROADCAST,
          "and so does a frame for every component of another vehicle");
    std::vector<unsigned char> inside = send(One_Channel::Address(one.address(), PORT_B), 'I');
    check(link_destination(inside) == one.address(),
          "a frame for this vehicle carries our own MAC, which keeps it off the wire");
    std::vector<unsigned char> all_inside =
            send(One_Channel::Address(one.address(), One_Channel::PORT_ANY), 'L');
    check(link_destination(all_inside) == one.address(),
          "and so does one for every component of this vehicle");
    send(One_Channel::Address(Ethernet::Address::BROADCAST, PORT_B), 'M');
    send(One_Channel::Address::BROADCAST, 'E');

    check(finished.reached(3), "every receiver got the closing broadcast");
    on_two.stop();
    other_port.stop();
    on_lone.stop();
    reader_two.join();
    reader_other_port.join();
    reader_lone.join();
    check(heard_on_two == "UAME",
          "the second host's port gets its unicast, the whole-vehicle frame, the multicast and "
          "the broadcast");
    check(heard_on_other_port == "AE",
          "its other port gets only what was for every port: no unicast, no multicast");
    check(heard_on_lone == "ME", "the third host gets neither the other vehicle's frames nor ours");

    one.stop();
    two.stop();
    lone.stop();
}

// A frame cut short on the way, or sent by a peer that is not one of ours, can
// have a header announcing more payload than the frame carries. The receiver
// gets what is really there, never bytes read past the end of the frame.
void a_header_claiming_more_than_arrived_is_cut_to_what_did() {
    Lone_NIC nic;
    Lone_Channel channel(&nic);
    nic.start();
    Lone_Endpoint endpoint(&channel, Lone_Channel::Address(nic.address(), PORT_A));

    Ethernet::Frame frame = {};
    Exchange payload = {ANSWER, 7};
    unsigned int size = lay_out(&frame, Lone_Channel::PROTO, PORT_B, PORT_A, payload);
    const unsigned int MISSING = 2;
    Test_Bus::plant(&frame, size - MISSING);

    Message message;
    Latch arrived;
    std::thread reader([&] {
        if (endpoint.receive(&message)) {
            arrived.arrive();
        }
    });
    check(arrived.reached(1), "the truncated frame is still delivered");
    endpoint.stop();
    reader.join();

    check(message.size() == sizeof(payload) - MISSING,
          "holding only the payload bytes that arrived, not the size its header claims");
    check(std::memcmp(message.data(), &payload, message.size()) == 0, "and those bytes intact");
    nic.stop();
}

// Leaving is one way only, and has to leave nothing behind: no buffer held by a
// reader that stopped, no delivery to an end-point that is gone.
void a_stopped_end_point_stops_being_delivered_to() {
    Lone_NIC nic;
    Lone_Channel channel(&nic);
    nic.start();
    Lone_Endpoint sensor(&channel, Lone_Channel::Address(nic.address(), PORT_A));

    sensor.stop();
    Message incoming;
    check(!sensor.receive(&incoming), "receive returns after stop instead of blocking");

    // Frames keep arriving after it left. They have to go back to the pool, and
    // the pool has to be intact afterwards.
    const unsigned int AFTERWARDS = Lone_NIC::BUFFER_SIZE * 2;
    Ethernet::Frame frame = {};
    Exchange payload = {ANSWER, 0};
    for (unsigned int i = 0; i < AFTERWARDS; ++i) {
        unsigned int size =
                lay_out(&frame, Lone_Channel::PROTO, PORT_B, Lone_Channel::PORT_ANY, payload);
        Test_Bus::plant(&frame, size);
    }

    // A second end-point on the same port shows the pool survived: it only gets
    // a buffer if there is one left to give.
    Lone_Endpoint replacement(&channel, Lone_Channel::Address(nic.address(), PORT_A));
    Latch arrived;
    std::thread reader([&] {
        Message message;
        while (replacement.receive(&message)) {
            arrived.arrive();
        }
    });

    unsigned int size =
            lay_out(&frame, Lone_Channel::PROTO, PORT_B, Lone_Channel::PORT_ANY, payload);
    Test_Bus::plant(&frame, size);
    check(arrived.reached(1), "the end-point that took its place is delivered to");

    replacement.stop();
    reader.join();
    nic.stop();
}

// M = {origin, payload}: the library stamps the sender's address on reception,
// so a message can be answered without the payload carrying the sender.
void a_received_message_reports_its_origin() {
    One_NIC one;
    One_Channel channel_one(&one);
    one.start();

    Two_NIC two;
    Two_Channel channel_two(&two);
    two.start();

    One_Endpoint sender(&channel_one, One_Channel::Address(one.address(), PORT_A));
    Two_Endpoint receiver(&channel_two, Two_Channel::Address(two.address(), PORT_B));

    Message incoming;
    Latch arrived;
    std::thread reader([&] {
        if (receiver.receive(&incoming)) {
            arrived.arrive();
        }
    });

    Exchange question = {ASK, 1};
    Message outgoing(&question, sizeof(question));
    check(sender.send(&outgoing), "the sender puts a message on the channel");
    check(arrived.reached(1), "which the receiver gets");
    check(incoming.origin().paddr == one.address(),
          "stamped with the sender's physical address");
    check(incoming.origin().port == PORT_A, "and the sender's port");

    receiver.stop();
    reader.join();
    one.stop();
    two.stop();
}

// M = {origin, timestamp, payload}: the library stamps the synchronised time at
// the origin and delivers it, so a reading can be placed in time network-wide.
void a_received_message_carries_its_timestamp() {
    One_NIC one;
    One_Channel channel_one(&one);
    one.start();

    Two_NIC two;
    Two_Channel channel_two(&two);
    two.start();

    One_Endpoint sender(&channel_one, One_Channel::Address(one.address(), PORT_A));
    Two_Endpoint receiver(&channel_two, Two_Channel::Address(two.address(), PORT_B));

    Message incoming;
    Latch arrived;
    std::thread reader([&] {
        if (receiver.receive(&incoming)) {
            arrived.arrive();
        }
    });

    long long before = sender.now();
    Exchange question = {ASK, 1};
    Message outgoing(&question, sizeof(question));
    check(sender.send(&outgoing), "the sender puts a message on the channel");
    check(arrived.reached(1), "which the receiver gets");
    check(incoming.timestamp() >= before, "stamped with a time no earlier than the send");
    check(incoming.timestamp() <= receiver.now(), "and no later than its arrival");

    receiver.stop();
    reader.join();
    one.stop();
    two.stop();
}

// The PTP, alone, against a master this test plays. The slave's clock and the
// master's are synthetic, so every delay, offset and drift is known exactly and
// no exchange waits on the network. Each request is answered on the spot, with
// the time between two requests standing in for the period the slave waits.
struct Synthetic_Time {
    static Semaphore lock;
    static long long truth;        // the real time, which neither clock shows
    static long long slave_offset;  // what the PTP has corrected so far
    static long long master_ahead;
    static double master_rate;      // master ticks per real tick, 1 means no drift
    static std::vector<long long> delays;  // one-way, per exchange; the last repeats
    static unsigned int exchanges;
    static long long step;           // real time between two requests
    static unsigned int posts;
    static Semaphore synchronised;
    // Counted from the first request after the slave synchronised.
    static unsigned int after_sync;
    static unsigned int held_exchange;  // its reply is held on the way back
    static long long held_ns;
    static unsigned int watch_until;  // posts watched once this request is sent
    static Semaphore watched;
    static long long worst_after_sync;  // master minus slave after a correction

    static void reset(long long ahead, double rate, std::vector<long long> d, long long between) {
        truth = 1000000000LL;
        slave_offset = 0;
        master_ahead = ahead;
        master_rate = rate;
        delays = std::move(d);
        exchanges = 0;
        step = between;
        posts = 0;
        after_sync = 0;
        held_exchange = 0;
        held_ns = 0;
        watch_until = 0;
        worst_after_sync = 0;
    }
    static long long master() {
        return static_cast<long long>(truth * master_rate) + master_ahead;
    }
};
Semaphore Synthetic_Time::lock{1};
long long Synthetic_Time::truth;
long long Synthetic_Time::slave_offset;
long long Synthetic_Time::master_ahead;
double Synthetic_Time::master_rate;
std::vector<long long> Synthetic_Time::delays;
unsigned int Synthetic_Time::exchanges;
long long Synthetic_Time::step;
unsigned int Synthetic_Time::posts;
Semaphore Synthetic_Time::synchronised{0};
unsigned int Synthetic_Time::after_sync;
unsigned int Synthetic_Time::held_exchange;
long long Synthetic_Time::held_ns;
unsigned int Synthetic_Time::watch_until;
Semaphore Synthetic_Time::watched{0};
long long Synthetic_Time::worst_after_sync;

const Ethernet::Address SLAVE_MAC(0x02, 0, 0, 0, 0, 0x02);
const Ethernet::Address MASTER_MAC(0x02, 0, 0, 0, 0, 0xFE);

// What the PTP needs from the Protocol, over synthetic time.
struct Synthetic_Slave {
    static PTP<Synthetic_Slave> *ptp;

    static long long now() {
        return Synthetic_Time::truth + Synthetic_Time::slave_offset;
    }
    static long long kernel_time() {
        return Synthetic_Time::truth;
    }
    static void adjust_clock(long long delta) {
        Synthetic_Time::lock.p();
        Synthetic_Time::slave_offset += delta;
        if (Synthetic_Time::posts > 0) {
            long long error = std::llabs(Synthetic_Time::master() - now());
            Synthetic_Time::worst_after_sync = std::max(Synthetic_Time::worst_after_sync, error);
        }
        Synthetic_Time::lock.v();
    }
    static void synchronized() {
        ++Synthetic_Time::posts;
        Synthetic_Time::synchronised.v();
    }
    static const Ethernet::Address &address() {
        return SLAVE_MAC;
    }
    static Position position() {
        return Position(250, 250);
    }
    static int send_ptp(const void *data, unsigned int size, Position where);
};
PTP<Synthetic_Slave> *Synthetic_Slave::ptp = nullptr;

int Synthetic_Slave::send_ptp(const void *data, unsigned int size, Position where) {
    check(where == position(), "a vehicle asks from where it is");
    typedef PTP<Synthetic_Slave>::Frame Frame;
    Frame request;
    std::memcpy(&request, data, sizeof(request));
    Synthetic_Time::lock.p();
    unsigned int index = Synthetic_Time::exchanges++;
    long long delay = Synthetic_Time::delays[index < Synthetic_Time::delays.size()
                                                     ? index
                                                     : Synthetic_Time::delays.size() - 1];
    Synthetic_Time::truth += delay;
    Frame reply = {};
    reply.type = PTP<Synthetic_Slave>::REPLY;
    std::memcpy(reply.target, SLAVE_MAC.bytes(), Ethernet::ADDRESS_SIZE);
    reply.sequence = request.sequence;
    reply.t1 = request.t1;
    reply.t2 = Synthetic_Time::master();
    reply.t3 = reply.t2;
    Synthetic_Time::truth += delay;
    if (Synthetic_Time::posts > 0) {
        ++Synthetic_Time::after_sync;
        if (Synthetic_Time::after_sync == Synthetic_Time::held_exchange) {
            Synthetic_Time::truth += Synthetic_Time::held_ns;
        }
        if (Synthetic_Time::after_sync == Synthetic_Time::watch_until) {
            Synthetic_Time::watched.v();
        }
    }
    long long t4 = kernel_time();
    Synthetic_Time::truth += Synthetic_Time::step;
    Synthetic_Time::lock.v();
    ptp->on_ptp(MASTER_MAC, position(), reply, t4);
    return static_cast<int>(size);
}

// Runs a slave until it reports synchronised, or gives up after a bound that
// only a broken PTP reaches.
bool synchronise(PTP<Synthetic_Slave> *ptp) {
    Synthetic_Slave::ptp = ptp;
    return Synthetic_Time::synchronised.timed_p(20000);
}

// The delay of the first exchanges is all over the place, the way it is while
// a machine boots, and then settles. Calibration has to run until it settles,
// then stop, and the offset it applied has to be the master's.
void ptp_calibrates_until_the_delay_settles() {
    const long long ahead = 3000000;  // the master is 3 ms ahead of the slave
    Synthetic_Time::reset(ahead, 1.0, {4000000, 500000, 3000000, 900000, 200000, 200000},
                          50000000);
    Synthetic_Slave::ptp = nullptr;
    {
        PTP<Synthetic_Slave> slave(PTP<Synthetic_Slave>::SLAVE);
        check(synchronise(&slave), "the slave synchronises");
        check(slave.state() == PTP<Synthetic_Slave>::SYNCHRONIZED, "and says so");
        Synthetic_Time::lock.p();
        unsigned int exchanges = Synthetic_Time::exchanges;
        long long error = Synthetic_Time::slave_offset - ahead;
        Synthetic_Time::lock.v();
        check(exchanges > 5, "not before the delay settled");
        check(error < 1000 && error > -1000, "and its clock follows the master's");
        // Stopping on the first two samples would have learnt 2.25 ms.
        long long mean = slave.mean_delay();
        check(mean > 200000 && mean < 1000000,
              "the delay it learnt is the settled one, the boot noise averaged away");
    }
    check(Synthetic_Time::posts == 1, "its agents are let through once, at the end");
}

// The period is how long the slave's clock takes to drift half the delay away
// from the master's. Here the master runs 100 ppm fast and the delay is 200 us,
// so 100 us of drift takes one second.
void ptp_takes_its_period_from_the_drift() {
    Synthetic_Time::reset(0, 1.0001, {200000}, 100000000);
    {
        PTP<Synthetic_Slave> slave(PTP<Synthetic_Slave>::SLAVE);
        check(synchronise(&slave), "the slave synchronises against a drifting master");
        long long period = slave.period();
        check(period >= 900000000 && period <= 1200000000,
              "its period is the second the drift takes to reach half the delay");
    }
}

// A master that does not drift at all would leave a slave never resynchronising.
// The period stops at the five seconds agreed in class.
void ptp_resynchronises_at_least_every_five_seconds() {
    Synthetic_Time::reset(0, 1.0, {200000}, 500000000);
    {
        PTP<Synthetic_Slave> slave(PTP<Synthetic_Slave>::SLAVE);
        check(synchronise(&slave), "the slave synchronises against a perfect master");
        check(slave.period() == PTP<Synthetic_Slave>::MAX_PERIOD_NS,
              "and comes back to it every five seconds all the same");
    }
}

// Once synchronised, the machine hosting the VM holds the reply of one exchange
// 5 ms on its way back. That exchange's offset is 2.5 ms wrong, and correcting
// by it would leave the slave that far from the master until the next period:
// a message stamped meanwhile would arrive before it left. It is the slowest of
// its burst, so it is never the one corrected by.
void ptp_never_corrects_by_an_exchange_the_host_held() {
    Synthetic_Time::reset(3000000, 1.001, {200000}, 10000000);
    Synthetic_Time::held_exchange = 2;
    Synthetic_Time::held_ns = 5000000;
    Synthetic_Time::watch_until = 3 * PTP<Synthetic_Slave>::BURST;
    {
        PTP<Synthetic_Slave> slave(PTP<Synthetic_Slave>::SLAVE);
        check(synchronise(&slave), "the slave synchronises");
        check(Synthetic_Time::watched.timed_p(20000), "and keeps resynchronising after it");
        Synthetic_Time::lock.p();
        long long worst = Synthetic_Time::worst_after_sync;
        Synthetic_Time::lock.v();
        check(worst < 1000000,
              "its clock never strays a millisecond from the master's, held exchange and all");
    }
}

// What the master's side of the PTP sees, and what it sends.
struct Synthetic_Master {
    static std::vector<PTP<Synthetic_Master>::Frame> sent;
    static std::vector<Position> positions;
    static unsigned int posts;

    static long long now() {
        return 7000000;
    }
    static long long kernel_time() {
        return 7000000;
    }
    static void adjust_clock(long long) {
        check(false, "the master never corrects its own clock");
    }
    static void synchronized() {
        ++posts;
    }
    static const Ethernet::Address &address() {
        return MASTER_MAC;
    }
    static Position position() {
        return Position();
    }
    static int send_ptp(const void *data, unsigned int size, Position where) {
        PTP<Synthetic_Master>::Frame frame;
        std::memcpy(&frame, data, sizeof(frame));
        sent.push_back(frame);
        positions.push_back(where);
        return static_cast<int>(size);
    }
};
std::vector<PTP<Synthetic_Master>::Frame> Synthetic_Master::sent;
std::vector<Position> Synthetic_Master::positions;
unsigned int Synthetic_Master::posts = 0;

// The central RSU: its clock is the reference, so its machine's agents may talk
// at once, and it answers each request with the times the slave needs.
void the_master_answers_and_never_waits() {
    PTP<Synthetic_Master> master(PTP<Synthetic_Master>::MASTER);
    check(Synthetic_Master::posts == 1, "the master lets its agents through at once");

    PTP<Synthetic_Master>::Frame request = {};
    request.type = PTP<Synthetic_Master>::REQUEST;
    request.sequence = 9;
    request.t1 = 1000;
    master.on_ptp(SLAVE_MAC, Position(250, 250), request, 5000000);

    check(Synthetic_Master::sent.size() == 1, "it answers the request");
    check(Synthetic_Master::positions.front() == Position(),
          "stamped with no position, since it is in no quadrant");
    const PTP<Synthetic_Master>::Frame &reply = Synthetic_Master::sent.front();
    check(reply.type == PTP<Synthetic_Master>::REPLY && reply.sequence == 9 &&
                  std::memcmp(reply.target, SLAVE_MAC.bytes(), Ethernet::ADDRESS_SIZE) == 0,
          "naming the slave and the request it answers");
    check(reply.t1 == 1000 && reply.t2 == 5000000 && reply.t3 == 7000000,
          "with the slave's departure, its own arrival and its own departure");
}

// The reserved port belongs to the PTP. A frame on it is never delivered, not
// even to an end-point that took that very port.
void a_ptp_frame_never_reaches_an_end_point() {
    Two_NIC two;
    Two_Channel channel_two(&two);
    two.start();
    Two_Endpoint squatter(&channel_two,
                          Two_Channel::Address(two.address(), Two_Channel::PORT_PTP));

    Ethernet::Frame frame = {};
    Exchange payload = {ASK, 1};
    unsigned int size = lay_out(&frame, Two_Channel::PROTO, PORT_A, Two_Channel::PORT_PTP, payload);
    Test_Bus::plant(&frame, size);
    Exchange after = {'Z', 2};
    size = lay_out(&frame, Two_Channel::PROTO, PORT_A, Two_Channel::PORT_ANY, after);
    Test_Bus::plant(&frame, size);

    Message message;
    check(squatter.receive(&message) && static_cast<const Exchange *>(message.data())->kind == 'Z',
          "the end-point on the PTP's port gets the next frame, never the PTP's");

    Exchange forged = {ASK, 3};
    Message toward_ptp(&forged, sizeof(forged));
    toward_ptp.destination(Ethernet::Address::BROADCAST, Two_Channel::PORT_PTP);
    check(!squatter.send(&toward_ptp), "and no end-point can send on it either");
    squatter.stop();
    two.stop();
}

// Nobody talks before the vehicle's clock is synchronised: an end-point is only
// handed back once the gateway's PTP opens the gate on the bus. Two processes
// over the real bus, as a component and its gateway are; this one plays the
// gateway's part by hand.
void an_end_point_waits_for_the_clock() {
    alarm(20);
    shared_stack_key = bus_key(13);
    int ready[2];
    check(pipe(ready) == 0, "a pipe for the component to report on");

    pid_t component = fork();
    if (component == 0) {
        alarm(10);
        close(ready[0]);
        bool ok;
        {
            Gated_NIC nic;
            Gated_Channel channel(&nic);
            nic.start();
            Gated_Endpoint endpoint(&channel, Gated_Channel::Address(nic.address(), PORT_A));
            ok = say(ready[1]);
            nic.stop();
        }
        _exit(ok ? 0 : 1);
    }
    close(ready[1]);

    {
        Local_Bus vehicle(shared_stack_key);
        pollfd fd = {ready[0], POLLIN, 0};
        check(poll(&fd, 1, 500) == 0,
              "the end-point is not handed back while the clock is not synchronised");
        vehicle.synchronized();
        check(wait_for(ready[0]), "and is, once the gateway says it is");
        check(exited_cleanly(component), "the component leaves cleanly");
    }
    check(bus_is_gone(shared_stack_key), "and the bus goes with them");
    close(ready[0]);
    alarm(0);
}

}  // namespace

int main() {
    // These fork, or count signals the process receives, so they run before
    // any thread exists.
    a_burst_on_a_real_socket_raises_one_sigio();
    private_memory_does_not_cross_a_process_boundary();
    the_local_bus_carries_frames_between_processes();
    a_full_mailbox_only_costs_its_own_reader();
    producers_in_parallel_do_not_corrupt_a_mailbox();
    processes_that_start_together_find_one_bus();
    a_mailbox_under_load_refuses_without_blocking_or_corrupting();
    a_signal_while_joining_does_not_break_the_join();
    a_mailbox_nobody_holds_is_skipped();
    a_bus_takes_at_most_its_members();
    the_whole_stack_runs_over_shared_memory_between_processes();
    an_end_point_waits_for_the_clock();
    ethernet_layout();
    protocol_addressing();
    protocol_header_is_network_order();
    a_position_falls_in_the_right_quadrant();
    message_clamps_to_its_capacity();
    ordered_list_selects_by_condition();
    list_is_a_bounded_queue();
    conditional_observer_notifies_only_its_condition();
    concurrent_observer_queues_and_releases();
    an_observed_refuses_more_observers_than_it_holds();
    the_last_reader_of_a_buffer_is_the_one_that_frees_it();
    the_nic_counts_what_it_sends_and_what_it_refuses();
    the_receive_thread_delivers_what_was_already_queued();
    a_socket_that_fails_is_counted_and_the_thread_carries_on();
    a_sent_frame_has_the_layout_the_capture_expects();
    frames_that_cannot_be_read_go_back_to_the_pool();
    a_pool_that_runs_out_is_woken_by_a_buffer_coming_back();
    a_stopped_end_point_stops_being_delivered_to();
    a_header_claiming_more_than_arrived_is_cut_to_what_did();
    a_burst_coalesces_into_one_wakeup_so_the_socket_has_to_be_drained();
    several_application_threads_share_one_end_point();
    the_whole_stack_carries_messages_between_two_hosts();
    a_received_message_reports_its_origin();
    a_received_message_carries_its_timestamp();
    ptp_calibrates_until_the_delay_settles();
    ptp_takes_its_period_from_the_drift();
    ptp_resynchronises_at_least_every_five_seconds();
    ptp_never_corrects_by_an_exchange_the_host_held();
    the_master_answers_and_never_waits();
    a_ptp_frame_never_reaches_an_end_point();
    an_address_reaches_exactly_what_it_names();
    the_gateway_keeps_local_frames_in_and_carries_the_rest();
    the_gateway_drains_a_burst_behind_one_notification();
    the_gateway_only_hears_its_own_quadrant();
    the_position_a_vehicle_sends_is_the_one_it_is_at();
    a_vehicle_talks_inside_and_out_through_its_gateway();

    if (failures != 0) {
        std::printf("unit tests: %u failed\n", failures);
        return 1;
    }
    std::printf("unit tests: all checks passed\n");
    return 0;
}
