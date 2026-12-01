/**
 * unit-tests.cpp
 * INE5424
 */

#include <sys/sem.h>
#include <sys/mman.h>
#include <sys/shm.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "lib/include/local_bus.h"
#include "lib/include/stack.h"

namespace {

unsigned int failures = 0;

void check(bool condition, const char *what) {
    if (!condition) {
        std::printf("FAIL %s\n", what);
        ++failures;
    }
}

// Runs one test and says out loud what it checked and whether it held.
template <typename F>
void secure(const char *what, F test) {
    const unsigned int before = failures;
    test();
    std::printf("P6 security: %s: %s\n", what, failures == before ? "PASS" : "FAIL");
}

void sleep_ms(unsigned int ms) {
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

// Polls for up to two seconds.
bool eventually(const std::function<bool()> &condition) {
    for (int i = 0; i < 200; ++i) {
        if (condition()) {
            return true;
        }
        sleep_ms(10);
    }
    return false;
}

const unsigned short PORT_A = 1;
const unsigned short PORT_B = 2;

// Where every host stands; the tests move it.
Semaphore host_lock{1};
Position host_position(250, 250);

void place(short x, short y) {
    host_lock.p();
    host_position = Position(x, y);
    host_lock.v();
}

struct Host_GPS {
    static Position position() {
        host_lock.p();
        Position here = host_position;
        host_lock.v();
        return here;
    }
};

struct Host_Clock {
    static long long kernel() {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
                       std::chrono::steady_clock::now().time_since_epoch())
                .count();
    }
    static long long now() {
        return kernel() + offset;
    }
    static void adjust(long long delta) {
        offset += delta;
    }
    static long long offset;
};
long long Host_Clock::offset = 0;

// Drawn per run, so no secret is written down.
struct Host_Secret {
    static unsigned long long value() {
        static const unsigned long long secret =
                static_cast<unsigned long long>(std::random_device{}()) << 32 |
                std::random_device{}();
        return secret;
    }
};

// An in-process network: a frame one member sends reaches every other member.
// Everything sent is also logged for the tests to inspect.
class Wire {
 public:
    static std::vector<std::vector<unsigned char>> log() {
        lock().p();
        std::vector<std::vector<unsigned char>> all = sent();
        lock().v();
        return all;
    }

 protected:
    explicit Wire(unsigned char host) : _address(0x02, 0, 0, 0, 0, host) {
        lock().p();
        members().push_back(this);
        lock().v();
    }

    ~Wire() {
        lock().p();
        for (auto it = members().begin(); it != members().end(); ++it) {
            if (*it == this) {
                members().erase(it);
                break;
            }
        }
        lock().v();
    }

    int send(const void *frame, unsigned int size) {
        const unsigned char *bytes = static_cast<const unsigned char *>(frame);
        lock().p();
        sent().emplace_back(bytes, bytes + size);
        // Like SIGIO, one wake-up for a burst: the drain has to empty the inbox.
        for (Wire *member : members()) {
            if (member != this) {
                bool idle = member->_inbox.empty();
                member->_inbox.emplace_back(bytes, bytes + size);
                if (idle) {
                    member->_arrival.v();
                }
            }
        }
        lock().v();
        return static_cast<int>(size);
    }

    int receive(void *frame, unsigned int size) {
        lock().p();
        unsigned int length = 0;
        if (!_inbox.empty()) {
            length = std::min<std::size_t>(_inbox.front().size(), size);
            std::memcpy(frame, _inbox.front().data(), length);
            _inbox.pop_front();
        }
        lock().v();
        return static_cast<int>(length);
    }

    const Ethernet::Address &address() const {
        return _address;
    }
    void wait_event() {
        _arrival.p();
    }
    void signal_event() {
        _arrival.v();
    }

    // Only the local bus has a clock gate; between hosts it is always open.
    void wait_synchronized() {
    }
    void synchronized() {
    }

    // Each host keeps its own key.
    unsigned long long key() {
        lock().p();
        unsigned long long key = _key;
        lock().v();
        return key;
    }
    void key(unsigned long long key) {
        lock().p();
        _key = key;
        lock().v();
    }

 private:
    static Semaphore &lock() {
        static Semaphore one{1};
        return one;
    }
    static std::vector<Wire *> &members() {
        static std::vector<Wire *> all;
        return all;
    }
    static std::vector<std::vector<unsigned char>> &sent() {
        static std::vector<std::vector<unsigned char>> all;
        return all;
    }

    Ethernet::Address _address;
    unsigned long long _key = 0;
    std::deque<std::vector<unsigned char>> _inbox;
    Semaphore _arrival{0};
};

// One type per host, since a Protocol's state is static per type.
template <unsigned char HOST>
class Wire_Engine : public Wire {
 protected:
    Wire_Engine() : Wire(HOST) {
    }
};

template <unsigned char HOST>
class Wire_NIC : public NIC<Wire_Engine<HOST>> {
 public:
    using NIC<Wire_Engine<HOST>>::start;
    using NIC<Wire_Engine<HOST>>::stop;
};

}  // namespace

template <unsigned char HOST>
struct Traits<Protocol<Wire_NIC<HOST>, Wire_NIC<HOST>>> : Traits<Protocol<>> {
    typedef Host_Clock Clock;
    typedef Host_GPS GPS;
    typedef Host_Secret Secret;
};

namespace {

template <unsigned char HOST>
class Wire_Protocol : public Protocol<Wire_NIC<HOST>, Wire_NIC<HOST>> {
 public:
    explicit Wire_Protocol(Wire_NIC<HOST> *nic) : Protocol<Wire_NIC<HOST>, Wire_NIC<HOST>>(nic) {
    }
};

// A machine on the wire with its own stack.
template <unsigned char HOST>
struct Host {
    Wire_NIC<HOST> nic;
    Wire_Protocol<HOST> protocol{&nic};

    Host() {
        Wire_Protocol<HOST>::init(Wire_Protocol<HOST>::COMPONENT);
    }
    ~Host() {
        nic.stop();
    }

    typename Wire_Protocol<HOST>::Address at(unsigned short port) {
        return typename Wire_Protocol<HOST>::Address(nic.address(), port);
    }
};

typedef Protocol<>::Header Header;

// Tags a frame built by hand as `src` would with `key`.
void sign(std::vector<unsigned char> *payload, const Ethernet::Address &src,
          unsigned long long key = 0) {
    Header header;
    std::memcpy(&header, payload->data(), sizeof(header));
    header.tag(Protocol<>::tag(src, header, payload->data() + sizeof(Header), key));
    std::memcpy(payload->data(), &header, sizeof(header));
}

// A frame as another machine would put it on the wire.
std::vector<unsigned char> frame_from(const Ethernet::Address &src, std::uint32_t from,
                                      std::uint32_t to, Position position, char letter) {
    std::vector<unsigned char> payload(sizeof(Header) + 1);
    Header header(Ethernet::Address::BROADCAST, from, to, 1, 0, position);
    std::memcpy(payload.data(), &header, sizeof(header));
    payload[sizeof(Header)] = static_cast<unsigned char>(letter);
    sign(&payload, src);
    return payload;
}

// ---------------------------------------------------------------------- P1

void the_wire_formats_are_fixed() {
    check(sizeof(Ethernet::Header) == 14, "the Ethernet header is 14 bytes");

    const Ethernet::Address host(0x02, 0, 0, 0, 0, 0x07);
    Header header(host, 0x01020304, 0x05060708, 0x090A, 0x15161718191A1B1CLL,
                  Position(0x1112, 0x1314));
    unsigned char wire[sizeof(Header)];
    std::memcpy(wire, &header, sizeof(wire));
    const unsigned char expected[] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x07, 0x01, 0x02, 0x03, 0x04,
                                      0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x11, 0x12, 0x13, 0x14,
                                      0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C,
                                      0, 0, 0, 0, 0, 0, 0, 0};
    check(sizeof(Header) == sizeof(expected) && std::memcmp(wire, expected, sizeof(wire)) == 0,
          "the protocol header is host, ports, size, position, timestamp and tag in network order");
    check(header.from() == 0x01020304 && header.to() == 0x05060708 &&
                  header.timestamp() == 0x15161718191A1B1CLL &&
                  header.position() == Position(0x1112, 0x1314),
          "and reads back the same");
    header.tag(0x2122232425262728ULL);
    std::memcpy(wire, &header, sizeof(wire));
    check(wire[28] == 0x21 && wire[35] == 0x28 && header.tag() == 0x2122232425262728ULL,
          "the tag goes last");

    typedef Smart_Data<Wire_Protocol<1>> Smart;
    check(sizeof(Smart::Interest) == 5 && sizeof(Smart::Response) == 5,
          "an interest and a response are a kind byte and a 32-bit field; the type is the port");
    check(TEDS::unit(0, 0, 0, 0, 1, 0, 0) == 0x08898888u,
          "a TEDS code is the SI exponents offset by 8, four bits each");
}

// Send buffers run out without touching the receive half, and come back.
void the_nic_pool_runs_out_and_recovers() {
    Wire_NIC<0x30> nic;
    std::vector<NIC<Wire_Engine<0x30>>::Buffer *> taken;
    for (unsigned int i = 0; i < Traits<NIC<Wire_Engine<0x30>>>::SEND_BUFFERS; ++i) {
        taken.push_back(nic.alloc(Ethernet::Address::BROADCAST, 0x88B5, 10));
    }
    check(taken.back() != nullptr, "every send buffer can be taken");
    check(nic.alloc(Ethernet::Address::BROADCAST, 0x88B5, 10) == nullptr, "then there is none");
    nic.free(taken.back());
    check(nic.alloc(Ethernet::Address::BROADCAST, 0x88B5, 10) == taken.back(),
          "until one is freed");
    check(nic.alloc(Ethernet::Address::BROADCAST, 0x88B5, Ethernet::MTU + 1) == nullptr,
          "a payload past the MTU is refused");

    char data[3] = {'a', 'b', 'c'};
    unsigned int before = nic.statistics().tx_packets;
    for (auto *buf : taken) {
        nic.free(buf);
    }
    check(nic.send(Ethernet::Address::BROADCAST, 0x88B5, data, sizeof(data)) > 0 &&
                  nic.statistics().tx_packets == before + 1,
          "a send is counted");
}

// M = {origin, timestamp, payload}, with the sender's position (P1 to P4).
void a_message_crosses_with_origin_timestamp_and_position() {
    Host<1> one;
    Host<2> two;
    Communicator<Wire_Protocol<1>> sender(&one.protocol, one.at(PORT_A));
    Communicator<Wire_Protocol<2>> receiver(&two.protocol, two.at(PORT_B));

    long long before = Host_Clock::now();
    Message out("hi", 2);
    check(sender.send(&out), "the sender sends");

    Message in;
    check(receiver.receive(&in), "the receiver gets it");
    check(in.size() == 2 && std::memcmp(in.data(), "hi", 2) == 0, "with the payload");
    check(in.origin().paddr == one.nic.address() && in.origin().port == PORT_A,
          "from the sender's address and port");
    check(in.timestamp() >= before && in.timestamp() <= Host_Clock::now(),
          "stamped between sending and receiving");
    check(in.origin().position == Host_GPS::position(), "with the sender's position");
}

// {paddr, port} reaches what it names; stop() releases a blocked receive().
void an_address_reaches_what_it_names() {
    Host<1> one;
    Host<2> two;
    Communicator<Wire_Protocol<1>> sender(&one.protocol, one.at(PORT_A));
    Communicator<Wire_Protocol<2>> a(&two.protocol, two.at(PORT_A));
    Communicator<Wire_Protocol<2>> b(&two.protocol, two.at(PORT_B));
    a.listen(3);  // an end-point on two ports still gets each broadcast once

    auto send = [&](Ethernet::Address paddr, unsigned short port, char letter) {
        Message m(&letter, 1);
        m.destination(paddr, port);
        sender.send(&m);
    };
    send(two.nic.address(), PORT_A, '1');
    send(Ethernet::Address(0x02, 0, 0, 0, 0, 0x99), PORT_A, '2');
    send(Ethernet::Address::BROADCAST, PORT_B, '3');
    send(Ethernet::Address(), 0, '4');  // no destination: everyone

    // The wire keeps the order, so a '2' let in would show before the '4'.
    auto first_two = [](Communicator<Wire_Protocol<2>> *end_point) {
        std::string got;
        Message m;
        while (got.size() < 2 && end_point->receive(&m)) {
            got += *static_cast<const char *>(m.data());
        }
        return got;
    };
    check(first_two(&a) == "14", "one port gets what names it and what names everyone");
    check(first_two(&b) == "34", "the other likewise, and neither gets another machine's");

    bool released = false;
    std::thread blocked([&] {
        Message m;
        released = !a.receive(&m);
    });
    a.stop();
    blocked.join();
    check(released, "stop() wakes a receive() that had nothing to read");
    b.stop();
}

// ---------------------------------------------------------------------- P2

key_t bus_key(int n) {
    return getpid() * 16 + n;
}

bool bus_is_gone(key_t key) {
    return semget(key, 1, 0600) == -1 && shmget(key, 0, 0600) == -1;
}

// The bus's semaphores live in shared memory and wake another process.
void the_local_bus_crosses_processes() {
    const key_t key = bus_key(1);
    const unsigned int FRAMES = 100;
    int ready[2];
    check(pipe(ready) == 0, "a pipe");
    {
        Local_Bus bus(key);
        pid_t child = fork();
        if (child == 0) {
            alarm(10);
            bool ok = true;
            {
                Local_Bus mine(key);
                ok &= write(ready[1], "x", 1) == 1;
                for (unsigned int i = 0; i < FRAMES; ++i) {
                    mine.arrival().p();
                    unsigned int got = 0;
                    ok &= mine.consume(&got) == sizeof(got) && got == i;
                }
            }
            _exit(ok ? 0 : 1);
        }
        char byte;
        check(read(ready[0], &byte, 1) == 1, "the other process joined");
        for (unsigned int i = 0; i < FRAMES; ++i) {
            bus.produce(&i, sizeof(i));
        }
        int status = 0;
        waitpid(child, &status, 0);
        check(WIFEXITED(status) && WEXITSTATUS(status) == 0,
              "it was woken for every frame and got them in order");
    }
    check(bus_is_gone(key), "the last member to leave removes the bus");
    close(ready[0]);
    close(ready[1]);
}

void a_full_mailbox_refuses_without_blocking() {
    const key_t key = bus_key(2);
    {
        Local_Bus sender(key);
        Local_Bus reader(key);
        bool accepted = true;
        for (unsigned int i = 0; i < Local_Bus::CAPACITY; ++i) {
            accepted &= sender.produce(&i, sizeof(i));
        }
        check(accepted, "a mailbox takes as many frames as it has slots");
        unsigned int extra = 0;
        check(!sender.produce(&extra, sizeof(extra)), "the next one is refused at once");
        unsigned int got = 0;
        check(reader.consume(&got) == sizeof(got) && got == 0, "and the first is still first");
    }
    check(bus_is_gone(key), "the bus goes with its members");
}

// Two processes write into the same mailbox at once; its lock is what keeps
// them from taking the same slot.
void two_processes_writing_one_mailbox_lose_nothing() {
    const key_t key = bus_key(5);
    const unsigned int FRAMES = 500;
    int ready[2];
    int go[2];
    check(pipe(ready) == 0 && pipe(go) == 0, "two pipes");
    {
        Local_Bus reader(key);
        pid_t child[2];
        for (unsigned int who = 0; who < 2; ++who) {
            child[who] = fork();
            if (child[who] == 0) {
                alarm(10);
                bool ok = true;
                {
                    Local_Bus writer(key);
                    char byte;
                    ok &= write(ready[1], "x", 1) == 1 && read(go[0], &byte, 1) == 1;
                    for (unsigned int i = 0; i < FRAMES; ++i) {
                        unsigned int frame[2] = {who, i};
                        ok &= writer.produce(frame, sizeof(frame));
                    }
                }
                _exit(ok ? 0 : 1);
            }
        }
        char byte;
        check(read(ready[0], &byte, 1) == 1 && read(ready[0], &byte, 1) == 1,
              "both writers joined");
        check(write(go[1], "xx", 2) == 2, "and start together");

        bool exited = true;
        for (pid_t pid : child) {
            int status = 0;
            waitpid(pid, &status, 0);
            exited &= WIFEXITED(status) && WEXITSTATUS(status) == 0;
        }
        check(exited, "every frame went in");

        unsigned int next[2] = {0, 0};
        unsigned int got = 0;
        bool in_order = true;
        unsigned int frame[2];
        while (reader.consume(frame) == sizeof(frame)) {
            in_order &= frame[0] < 2 && frame[1] == next[frame[0]]++;
            ++got;
        }
        check(got == 2 * FRAMES && in_order, "the reader has all of them, none lost or doubled");
    }
    check(bus_is_gone(key), "the bus goes with its members");
    close(ready[0]);
    close(ready[1]);
    close(go[0]);
    close(go[1]);
}

// ------------------------------------------------------------- P2 and P4

const Ethernet::Address VEHICLE(0x02, 0, 0, 0, 0, 0x41);
key_t vehicle_key;

// A process of the vehicle, on the real local bus.
template <int PROCESS>
class Bus_Engine : public Shared_Engine {
 protected:
    Bus_Engine() : Shared_Engine(vehicle_key, VEHICLE) {
    }
};

template <int PROCESS>
class Bus_NIC : public NIC<Bus_Engine<PROCESS>> {
 public:
    using NIC<Bus_Engine<PROCESS>>::start;
    using NIC<Bus_Engine<PROCESS>>::stop;
};

}  // namespace

template <int PROCESS>
struct Traits<Protocol<Bus_NIC<PROCESS>, Wire_NIC<0x41>>> : Traits<Protocol<>> {
    typedef Host_Clock Clock;
    typedef Host_GPS GPS;
    typedef Host_Secret Secret;
};

namespace {

// The vehicle's raw socket is Wire_NIC<0x41>, VEHICLE's MAC.
template <int PROCESS>
class Bus_Protocol : public Protocol<Bus_NIC<PROCESS>, Wire_NIC<0x41>> {
 public:
    explicit Bus_Protocol(Bus_NIC<PROCESS> *nic) : Protocol<Bus_NIC<PROCESS>, Wire_NIC<0x41>>(nic) {
    }
};

// Its stack is built here and brought up by init(), as a test needs.
template <int PROCESS>
struct Process {
    Bus_NIC<PROCESS> nic;
    Bus_Protocol<PROCESS> protocol{&nic};

    ~Process() {
        nic.stop();
    }
};

// What the vehicle put on the wire, PTP left out.
std::vector<std::pair<char, Position>> vehicle_frames() {
    std::vector<std::pair<char, Position>> frames;
    for (const std::vector<unsigned char> &frame : Wire::log()) {
        Ethernet::Header ethernet;
        Header header;
        std::memcpy(&ethernet, frame.data(), sizeof(ethernet));
        std::memcpy(&header, frame.data() + sizeof(ethernet), sizeof(header));
        if (ethernet.src == VEHICLE && header.to() != Protocol<>::PORT_PTP) {
            frames.emplace_back(frame[sizeof(ethernet) + sizeof(header)], header.position());
        }
    }
    return frames;
}

// The gateway carries frames between the vehicle's bus and the wire, keeps
// frames for its own vehicle inside, and drops wire frames from another quadrant.
void the_gateway_routes_between_bus_and_wire() {
    vehicle_key = bus_key(3);
    place(250, 250);
    {
        Process<1> gateway;
        // No master answers here, so the test opens the gate the PTP would.
        Bus_Protocol<1>::synchronized();
        Bus_Protocol<1>::init(Bus_Protocol<1>::GATEWAY);
        Process<2> component;
        Bus_Protocol<2>::init(Bus_Protocol<2>::COMPONENT);
        Communicator<Bus_Protocol<2>> endpoint(&component.protocol, {VEHICLE, PORT_A});
        Wire_NIC<0x42> other;
        other.start();

        auto send = [&](Ethernet::Address paddr, char letter) {
            Message m(&letter, 1);
            m.destination(paddr, PORT_B);
            endpoint.send(&m);
        };
        std::size_t before = vehicle_frames().size();
        send(VEHICLE, 'I');
        send(Ethernet::Address::BROADCAST, 'E');
        check(eventually([&] { return vehicle_frames().size() == before + 1; }),
              "a frame leaves the vehicle");
        check(vehicle_frames().back().first == 'E',
              "the broadcast, never the one for this vehicle");
        check(vehicle_frames().back().second == Position(250, 250),
              "stamped with where the vehicle is");

        auto inject = [&](Position from, char letter) {
            std::vector<unsigned char> payload =
                    frame_from(other.address(), PORT_B, PORT_A, from, letter);
            other.send(Ethernet::Address::BROADCAST, 0x88B5, payload.data(), payload.size());
        };
        inject(Position(750, 250), 'X');  // quadrant 2
        inject(Position(1500, 1500), 'Z');  // off the grid
        inject(Position(), 'N');  // no position: the central RSU
        // PTP is an escape: the protocol takes it, even from an end-point listening there.
        endpoint.listen(Bus_Protocol<2>::PORT_PTP);
        std::vector<unsigned char> ptp = frame_from(other.address(), Protocol<>::PORT_PTP,
                                                    Protocol<>::PORT_PTP, Position(100, 150), 'P');
        other.send(Ethernet::Address::BROADCAST, 0x88B5, ptp.data(), ptp.size());
        inject(Position(100, 150), 'W');  // quadrant 1, like the vehicle
        std::string heard;
        Message m;
        while (heard.size() < 2 && endpoint.receive(&m)) {
            heard += *static_cast<const char *>(m.data());
            if (heard.back() == 'W') {
                check(m.origin().paddr == other.address() && m.origin().port == PORT_B &&
                              m.origin().position == Position(100, 150),
                      "a frame from the wire keeps its origin and position");
            }
        }
        check(heard == "NW",
              "only frames from the vehicle's quadrant, or from none, get in, and no PTP");

        place(800, 200);
        inject(Position(600, 50), 'Y');
        check(endpoint.receive(&m) && *static_cast<const char *>(m.data()) == 'Y',
              "after driving into quadrant 2, that quadrant is heard");
        send(Ethernet::Address::BROADCAST, 'Q');
        check(eventually([&] { return vehicle_frames().back().first == 'Q'; }) &&
                      vehicle_frames().back().second == Position(800, 200),
              "and what it sends carries the new position");

        endpoint.stop();
        other.stop();
    }
    place(250, 250);
    check(bus_is_gone(vehicle_key), "the vehicle's bus goes with its processes");
}

// ---------------------------------------------------------------------- P3

const Ethernet::Address SLAVE_MAC(0x02, 0, 0, 0, 0, 0x02);
const Ethernet::Address MASTER_MAC(0x02, 0, 0, 0, 0, 0xFE);

// A master 3 ms ahead that runs 100 ppm fast, answering on the spot over a
// 200 us link; synthetic time moves 100 ms between two requests.
struct Fake_Link {
    static constexpr long long AHEAD = 3000000;
    static constexpr long long DELAY = 200000;
    static constexpr long long STEP = 100000000;

    // The slave's own thread calls send_ptp(), so only the pointer to it,
    // set by the test, needs the lock.
    static Semaphore lock;
    static PTP<Fake_Link> *ptp;
    static Semaphore opened;  // one post per time the gate opened
    static long long truth;
    static long long offset;

    struct Clock {
        static long long kernel() {
            return truth;
        }
        static long long now() {
            return truth + offset;
        }
        static void adjust(long long delta) {
            offset += delta;
        }
    };
    struct GPS {
        static Position position() {
            return Position(250, 250);
        }
    };
    typedef Host_Secret Secret;

    static long long master() {
        return truth + truth / 10000 + AHEAD;
    }
    static void synchronized() {
        opened.v();
    }
    static void keyed(unsigned long long) {
    }
    static const Ethernet::Address &address() {
        return SLAVE_MAC;
    }
    static void serve(PTP<Fake_Link> *slave) {
        lock.p();
        ptp = slave;
        lock.v();
    }

    static int send_ptp(const void *data, unsigned int size, Position) {
        PTP<Fake_Link>::Frame request;
        std::memcpy(&request, data, sizeof(request));
        lock.p();
        PTP<Fake_Link> *slave = ptp;
        lock.v();
        if (slave == nullptr || request.type != PTP<Fake_Link>::REQUEST) {
            return static_cast<int>(size);
        }
        PTP<Fake_Link>::Frame reply = {};
        reply.type = PTP<Fake_Link>::REPLY;
        std::memcpy(reply.target, SLAVE_MAC.bytes(), Ethernet::ADDRESS_SIZE);
        reply.sequence = request.sequence;
        reply.t1 = request.t1;
        truth += DELAY;
        reply.t2 = master();
        reply.t3 = reply.t2;
        truth += DELAY;
        long long t4 = truth;
        truth += STEP;
        slave->on_ptp(MASTER_MAC, Position(), reply, t4);
        return static_cast<int>(size);
    }
};
Semaphore Fake_Link::lock{1};
PTP<Fake_Link> *Fake_Link::ptp = nullptr;
Semaphore Fake_Link::opened{0};
long long Fake_Link::truth = 1000000000LL;
long long Fake_Link::offset = 0;

void a_slave_synchronises_to_the_master() {
    PTP<Fake_Link> *slave = new PTP<Fake_Link>(PTP<Fake_Link>::SLAVE);
    Fake_Link::serve(slave);
    check(Fake_Link::opened.timed_p(2000), "the slave synchronises and lets its agents through");
    long long period = slave->period();
    Fake_Link::serve(nullptr);
    delete slave;
    long long error = Fake_Link::master() - Fake_Link::Clock::now();
    check(error > -200000 && error < 200000, "its clock follows the master's within the drift");
    check(period > 800000000 && period < 1300000000,
          "it resynchronises in the time 100 ppm takes to drift half the delay");
    check(!Fake_Link::opened.try_p(), "and opens the gate once");
}

struct Fake_Master {
    static std::vector<std::pair<PTP<Fake_Master>::Frame, Position>> sent;
    struct Clock {
        static long long kernel() {
            return 7000000;
        }
        static long long now() {
            return 7000000;
        }
        static void adjust(long long) {
            check(false, "the master never corrects its clock");
        }
    };
    struct GPS {
        static Position position() {
            return Position();
        }
    };
    typedef Host_Secret Secret;
    static void synchronized() {
    }
    static void keyed(unsigned long long) {
    }
    static const Ethernet::Address &address() {
        return MASTER_MAC;
    }
    static int send_ptp(const void *data, unsigned int size, Position position) {
        PTP<Fake_Master>::Frame frame;
        std::memcpy(&frame, data, sizeof(frame));
        sent.emplace_back(frame, position);
        return static_cast<int>(size);
    }
};
std::vector<std::pair<PTP<Fake_Master>::Frame, Position>> Fake_Master::sent;

void the_master_answers_with_its_times() {
    PTP<Fake_Master> master(PTP<Fake_Master>::MASTER);
    PTP<Fake_Master>::Frame request = {};
    request.type = PTP<Fake_Master>::REQUEST;
    request.sequence = 9;
    request.t1 = 1000;
    master.on_ptp(SLAVE_MAC, Position(250, 250), request, 5000000);

    check(Fake_Master::sent.size() == 1, "the master answers");
    const PTP<Fake_Master>::Frame &reply = Fake_Master::sent.front().first;
    check(reply.type == PTP<Fake_Master>::REPLY && reply.sequence == 9 &&
                  std::memcmp(reply.target, SLAVE_MAC.bytes(), Ethernet::ADDRESS_SIZE) == 0,
          "naming the slave and its request");
    check(reply.t1 == 1000 && reply.t2 == 5000000 && reply.t3 == 7000000,
          "with t1, its arrival and its departure");
    check(Fake_Master::sent.front().second == Position(), "from no quadrant");
}

// ---------------------------------------------------------------------- P6

// Records what an RSU or a car sends and the last key it took.
struct Fake_Quadrant {
    typedef PTP<Fake_Quadrant>::Frame Frame;

    static Semaphore lock;
    static std::vector<Frame> sent;
    static unsigned long long key;

    struct Clock {
        static long long kernel() {
            return 0;
        }
        static long long now() {
            return 0;
        }
        static void adjust(long long) {
        }
    };
    struct GPS {
        static Position position() {
            return Position(250, 250);
        }
    };
    typedef Host_Secret Secret;

    static void synchronized() {
    }
    static void keyed(unsigned long long k) {
        lock.p();
        key = k;
        lock.v();
    }
    static const Ethernet::Address &address() {
        return SLAVE_MAC;
    }
    static int send_ptp(const void *data, unsigned int size, Position) {
        Frame frame;
        std::memcpy(&frame, data, sizeof(frame));
        lock.p();
        sent.push_back(frame);
        lock.v();
        return static_cast<int>(size);
    }

    static std::vector<Frame> of(unsigned char type) {
        std::vector<Frame> found;
        lock.p();
        for (const Frame &frame : sent) {
            if (frame.type == type) {
                found.push_back(frame);
            }
        }
        lock.v();
        return found;
    }
    static unsigned long long taken() {
        lock.p();
        unsigned long long k = key;
        lock.v();
        return k;
    }
};
Semaphore Fake_Quadrant::lock{1};
std::vector<Fake_Quadrant::Frame> Fake_Quadrant::sent;
unsigned long long Fake_Quadrant::key = 0;

// A car in a quadrant whose key it lacks sends JOIN; the RSU answers KEY with
// its key XORed with the secret, and the car takes it and stops asking.
void a_car_entering_a_quadrant_gets_the_key_from_its_rsu() {
    typedef PTP<Fake_Quadrant> Ptp;
    const Ethernet::Address RSU_MAC(0x02, 0, 0, 0, 0, 0xFA);
    Ptp rsu(Ptp::RELAY);
    unsigned long long quadrant_key = Fake_Quadrant::taken();
    Fake_Quadrant::keyed(0);
    Ptp car(Ptp::SLAVE);

    check(eventually([] { return !Fake_Quadrant::of(Ptp::JOIN).empty(); }),
          "the car, without the quadrant's key, sends JOIN");
    Ptp::Frame join = Fake_Quadrant::of(Ptp::JOIN).front();
    rsu.on_ptp(SLAVE_MAC, Position(), join, 0);
    check(Fake_Quadrant::of(Ptp::KEY).empty(), "the RSU answers no one off the grid");
    rsu.on_ptp(SLAVE_MAC, Position(250, 250), join, 0);
    std::vector<Ptp::Frame> keys = Fake_Quadrant::of(Ptp::KEY);
    check(keys.size() == 1 &&
                  std::memcmp(keys[0].target, SLAVE_MAC.bytes(), Ethernet::ADDRESS_SIZE) == 0,
          "but answers the car with KEY");
    if (keys.empty()) {
        return;
    }
    check(keys[0].key == (quadrant_key ^ Host_Secret::value()), "the key XORed with the secret");

    car.on_ptp(RSU_MAC, Position(250, 250), keys[0], 0);
    check(Fake_Quadrant::taken() == quadrant_key, "the car takes the quadrant's key");
    sleep_ms(2 * Ptp::JOIN_MS);
    std::size_t joins = Fake_Quadrant::of(Ptp::JOIN).size();
    sleep_ms(3 * Ptp::JOIN_MS);
    check(Fake_Quadrant::of(Ptp::JOIN).size() == joins, "and stops asking");
}

// Host 3 entered the quadrant and has no key yet: it drops what the others
// send, until it gets the key.
void a_car_without_the_key_drops_the_quadrants_messages() {
    Host<1> one;
    Host<2> two;
    Host<3> newcomer;
    const unsigned long long key = Host_Secret::value() + 1;
    Wire_Protocol<1>::keyed(key);
    Wire_Protocol<2>::keyed(key);
    Communicator<Wire_Protocol<1>> sender(&one.protocol, one.at(PORT_A));
    Communicator<Wire_Protocol<2>> member(&two.protocol, two.at(PORT_B));
    Communicator<Wire_Protocol<3>> outsider(&newcomer.protocol, newcomer.at(PORT_B));
    Wire_NIC<0x34> forger;
    forger.start();

    auto send = [&](char letter) {
        Message m(&letter, 1);
        m.destination(Ethernet::Address::BROADCAST, PORT_B);
        sender.send(&m);
    };
    auto next = [](auto *end_point) {
        Message m;
        end_point->receive(&m);
        return *static_cast<const char *>(m.data());
    };

    send('a');
    check(next(&member) == 'a', "a car with the key receives the message");
    // Tagged with a key that is not the quadrant's.
    std::vector<unsigned char> forged =
            frame_from(forger.address(), PORT_A, PORT_B, Position(250, 250), 'x');
    sign(&forged, forger.address(), key + 1);
    forger.send(Ethernet::Address::BROADCAST, 0x88B5, forged.data(), forged.size());
    // Tagged with the quadrant's key, then altered.
    std::vector<unsigned char> altered =
            frame_from(forger.address(), PORT_A, PORT_B, Position(250, 250), 'y');
    sign(&altered, forger.address(), key);
    altered[sizeof(Header)] = 'z';
    forger.send(Ethernet::Address::BROADCAST, 0x88B5, altered.data(), altered.size());
    check(eventually([] { return Wire_Protocol<2>::rejected() == 2; }),
          "a car with the key drops a frame under another key and one altered after tagging");
    check(eventually([] { return Wire_Protocol<3>::rejected() == 3; }),
          "the newcomer drops all three");
    Wire_Protocol<3>::keyed(key);
    send('b');
    // The wire keeps the order, so 'a', 'x' or 'z' let in would come first.
    check(next(&member) == 'b', "a frame whose tag fails is dropped");
    check(next(&outsider) == 'b', "the car without the key dropped 'a', and with it gets 'b'");
    forger.stop();
}

// ---------------------------------------------------------------------- P5

// A Smart_Data with a thread that keeps reading it, recording arrivals.
template <typename P>
class Listener {
 public:
    struct Arrival {
        std::uint32_t type;
        std::int32_t value;
        long long sent_at;  // the origin's timestamp
    };

    Listener(P *protocol, typename P::Address address) : smart(protocol, address) {
        _reader = std::thread([this] {
            typename Smart_Data<P>::Reading reading;
            while (smart.receive(&reading)) {
                _lock.p();
                _arrivals.push_back(
                        Arrival{reading.type, reading.value, reading.message.timestamp()});
                _lock.v();
            }
        });
    }

    ~Listener() {
        smart.stop();
        _reader.join();
    }

    std::vector<Arrival> arrivals() {
        _lock.p();
        std::vector<Arrival> got = _arrivals;
        _lock.v();
        return got;
    }

    // The shortest time between two arrivals, in ms.
    long long closest_ms() {
        std::vector<Arrival> got = arrivals();
        long long closest = 1000000;
        for (std::size_t i = 1; i < got.size(); ++i) {
            closest = std::min(closest, (got[i].sent_at - got[i - 1].sent_at) / 1000000);
        }
        return closest;
    }

    Smart_Data<P> smart;

 private:
    Semaphore _lock{1};
    std::vector<Arrival> _arrivals;
    std::thread _reader;
};

void a_producer_answers_an_interest_on_its_period() {
    Host<1> one;
    Host<2> two;
    Listener<Wire_Protocol<1>> producer(&one.protocol, one.at(PORT_A));
    producer.smart.produce(TEDS::TEMPERATURE, [] { return -7; });
    producer.smart.produce(TEDS::DISTANCE, [] { return 300; });
    Listener<Wire_Protocol<2>> consumer(&two.protocol, two.at(PORT_B));

    consumer.smart.subscribe(TEDS::VELOCITY, 100000);
    sleep_ms(400);
    check(producer.smart.sent() == 0 && consumer.arrivals().empty(),
          "nobody asked for what it produces, so it sends nothing");

    consumer.smart.subscribe(TEDS::TEMPERATURE, 100000);
    sleep_ms(1050);
    auto got = consumer.arrivals();
    check(got.size() >= 8 && got.size() <= 13, "asked every 100 ms, it answers about 10 times");
    bool right = true;
    for (const auto &arrival : got) {
        right &= arrival.type == TEDS::TEMPERATURE && arrival.value == -7;
    }
    check(right, "only in the type asked for, with the value read");
}

// It answers because it heard the interest, not because its application reads.
void a_producer_that_never_reads_still_answers() {
    Host<1> one;
    Host<2> two;
    Smart_Data<Wire_Protocol<1>> producer(&one.protocol, one.at(PORT_A));
    producer.produce(TEDS::TEMPERATURE, [] { return 21; });
    Listener<Wire_Protocol<2>> consumer(&two.protocol, two.at(PORT_B));
    consumer.smart.subscribe(TEDS::TEMPERATURE, 100000);
    check(eventually([&] { return consumer.arrivals().size() >= 3; }),
          "a producer whose application never calls receive is still heard");
}

// Interests travel to the type's port, so an end-point that does not observe
// it never sees them, nor the responses.
void a_type_reaches_only_who_wants_or_makes_it() {
    Host<1> one;
    Host<2> two;
    Listener<Wire_Protocol<1>> producer(&one.protocol, one.at(PORT_A));
    producer.smart.produce(TEDS::TEMPERATURE, [] { return 20; });
    Communicator<Wire_Protocol<2>> bystander(&two.protocol, two.at(PORT_A));
    Listener<Wire_Protocol<2>> consumer(&two.protocol, two.at(PORT_B));
    consumer.smart.subscribe(TEDS::TEMPERATURE, 100000);
    check(eventually([&] { return consumer.arrivals().size() >= 3; }), "the consumer is answered");

    bystander.stop();
    Message m;
    check(!bystander.receive(&m), "an end-point on another port of the same host got none of it");
}

// Responses carry the producer's timestamps, and those jitter. A consumer of
// 100 ms takes ten that come 99 ms apart, and drops only one that comes at
// half the period. Stamped by hand here, so the times are exact.
void a_consumer_drops_only_what_comes_clearly_too_soon() {
    Host<2> two;
    Wire_NIC<0x31> producer;
    producer.start();
    Listener<Wire_Protocol<2>> consumer(&two.protocol, two.at(PORT_B));
    consumer.smart.subscribe(TEDS::TEMPERATURE, 100000);

    typedef Smart_Data<Wire_Protocol<2>>::Response Response;
    auto respond = [&](long long ms, std::int32_t value) {
        std::vector<unsigned char> payload(sizeof(Header) + sizeof(Response));
        Header header(Ethernet::Address::BROADCAST, PORT_A, TEDS::TEMPERATURE, sizeof(Response),
                      ms * 1000000, Position(250, 250));
        Response response{Smart_Data<Wire_Protocol<2>>::RESPONSE,
                          static_cast<std::int32_t>(htonl(value))};
        std::memcpy(payload.data(), &header, sizeof(header));
        std::memcpy(payload.data() + sizeof(header), &response, sizeof(response));
        sign(&payload, producer.address());
        producer.send(Ethernet::Address::BROADCAST, 0x88B5, payload.data(), payload.size());
    };
    for (int k = 0; k < 10; ++k) {
        respond(1000 + 99 * k, k);
    }
    respond(1000 + 99 * 9 + 50, 50);
    respond(1000 + 99 * 9 + 100, 100);
    // The wire keeps the order, so once the last is in, the others were judged.
    auto last_in = [&] {
        auto got = consumer.arrivals();
        return !got.empty() && got.back().value == 100;
    };
    check(eventually(last_in) && consumer.arrivals().size() == 11,
          "ten 99 ms apart get in, one 50 ms after the last is dropped, the next gets in");
    producer.stop();
}

// Two consumers of one type, every 400 and every 600 ms: the producer answers
// every 200 ms, and each consumer drops what it did not ask for.
void the_producer_answers_at_the_gcd_and_each_consumer_at_its_own_period() {
    Host<1> one;
    Host<2> two;
    Host<3> three;
    Listener<Wire_Protocol<1>> producer(&one.protocol, one.at(PORT_A));
    producer.smart.produce(TEDS::PRESSURE, [] { return 1; });
    Listener<Wire_Protocol<2>> four(&two.protocol, two.at(PORT_B));
    Listener<Wire_Protocol<3>> six(&three.protocol, three.at(PORT_B));
    four.smart.subscribe(TEDS::PRESSURE, 400000);
    six.smart.subscribe(TEDS::PRESSURE, 600000);

    sleep_ms(300);
    unsigned int before = producer.smart.sent();
    std::size_t four_before = four.arrivals().size();
    std::size_t six_before = six.arrivals().size();
    sleep_ms(2400);
    unsigned int sent = producer.smart.sent() - before;
    check(sent >= 10 && sent <= 14,
          "the producer answers every 200 ms; at the shorter period it would be every 400");
    std::size_t at_four = four.arrivals().size() - four_before;
    std::size_t at_six = six.arrivals().size() - six_before;
    check(at_four >= 5 && at_four <= 7 && at_six >= 3 && at_six <= 5,
          "each consumer gets about its own share, 6 and 4 in 2.4 s");
    check(four.closest_ms() >= 360 && six.closest_ms() >= 540,
          "and never two closer than nine tenths of its period");
}

void an_interest_repeated_outlives_its_lease_and_reaches_a_late_producer() {
    typedef Smart_Data<Wire_Protocol<1>> Smart;
    Host<1> one;
    Host<2> two;
    Listener<Wire_Protocol<1>> producer(&one.protocol, one.at(PORT_A));
    {
        Listener<Wire_Protocol<2>> consumer(&two.protocol, two.at(PORT_B));
        consumer.smart.subscribe(TEDS::VOLTAGE, 100000);
        sleep_ms(300);
        producer.smart.produce(TEDS::VOLTAGE, [] { return 12000; });
        sleep_ms(Smart::RENEW_MS + 300);
        check(!consumer.arrivals().empty(),
              "a producer that came after the interest hears it repeated and answers");

        sleep_ms(Smart::LEASE_MS);
        std::size_t heard = consumer.arrivals().size();
        sleep_ms(500);
        check(consumer.arrivals().size() >= heard + 3,
              "repeated, the interest keeps being answered past its lease");
    }
    sleep_ms(Smart::LEASE_MS + 300);
    unsigned int settled = producer.smart.sent();
    sleep_ms(500);
    check(producer.smart.sent() == settled, "once the consumer is gone, the lease runs out");
}

// A vehicle that joins another quadrant gets that quadrant's key, and nobody
// there has heard its interests: it repeats them as the key changes, not a
// renewal (a second) later.
void a_new_key_makes_a_consumer_repeat_its_interests_at_once() {
    typedef Smart_Data<Wire_Protocol<2>> Smart;
    Host<1> one;
    Host<2> two;
    Communicator<Wire_Protocol<1>> ears(&one.protocol, one.at(PORT_A));
    ears.listen(TEDS::TEMPERATURE);
    std::atomic<unsigned int> interests{0};
    std::thread counter([&] {
        Message message;
        while (ears.receive(&message)) {
            if (message.destination().port == TEDS::TEMPERATURE) {
                ++interests;
            }
        }
    });

    Smart consumer(&two.protocol, two.at(PORT_B));
    consumer.subscribe(TEDS::TEMPERATURE, 100000);
    check(eventually([&] { return interests == 1; }), "the interest is sent when asked");

    sleep_ms(200);
    check(interests == 1, "and not again before its renewal");
    const unsigned long long key = 0x1122334455667788ULL;
    Wire_Protocol<1>::keyed(key);
    Wire_Protocol<2>::keyed(key);
    sleep_ms(Smart::KEY_POLL_MS * 3);
    check(interests == 2, "but the key changing repeats it at once, signed with the new key");

    consumer.stop();
    ears.stop();
    counter.join();
}

// 7 and 13 ms give a GCD of 1 ms. Stamped by hand one per ms for 1.3 s, the
// consumer of 13 ms takes one every 13 ms, not one every 12 as the slack
// alone would let in.
void a_fine_gcd_does_not_let_the_slack_add_up() {
    Host<2> two;
    Wire_NIC<0x32> producer;
    producer.start();
    Listener<Wire_Protocol<2>> consumer(&two.protocol, two.at(PORT_B));
    consumer.smart.subscribe(TEDS::DISTANCE, 13000);

    typedef Smart_Data<Wire_Protocol<2>>::Response Response;
    auto respond = [&](long long ms, std::int32_t value) {
        std::vector<unsigned char> payload(sizeof(Header) + sizeof(Response));
        Header header(Ethernet::Address::BROADCAST, PORT_A, TEDS::DISTANCE, sizeof(Response),
                      ms * 1000000, Position(250, 250));
        Response response{Smart_Data<Wire_Protocol<2>>::RESPONSE,
                          static_cast<std::int32_t>(htonl(value))};
        std::memcpy(payload.data(), &header, sizeof(header));
        std::memcpy(payload.data() + sizeof(header), &response, sizeof(response));
        sign(&payload, producer.address());
        producer.send(Ethernet::Address::BROADCAST, 0x88B5, payload.data(), payload.size());
    };
    for (int ms = 0; ms < 1300; ++ms) {
        respond(1000 + ms, ms);
    }
    respond(1000 + 1300 + 13, -1);
    auto last_in = [&] {
        auto got = consumer.arrivals();
        return !got.empty() && got.back().value == -1;
    };
    check(eventually(last_in), "the last response arrives");
    std::size_t got = consumer.arrivals().size() - 1;
    check(got == 101, "one every 13 ms from 0 to 1300, counted from when each was due");
    producer.stop();
}

// 1 and 1.5 ms have a GCD of 0.5 ms, faster than the producer can answer.
// Clamped to 1 ms, the 1.5 ms consumer would get answers 1 ms apart; rounded up
// to 2 ms, the GCD is 1 ms and both periods are multiples of it.
void a_period_finer_than_a_millisecond_is_rounded_up() {
    Host<1> one;
    Host<2> two;
    Host<3> three;
    Listener<Wire_Protocol<1>> producer(&one.protocol, one.at(PORT_A));
    producer.smart.produce(TEDS::VOLTAGE, [] { return 1; });
    Listener<Wire_Protocol<2>> a(&two.protocol, two.at(PORT_B));
    Listener<Wire_Protocol<3>> b(&three.protocol, three.at(PORT_B));
    a.smart.subscribe(TEDS::VOLTAGE, 1000);
    b.smart.subscribe(TEDS::VOLTAGE, 1500);
    sleep_ms(200);
    unsigned int before = producer.smart.sent();
    std::size_t b_before = b.arrivals().size();
    sleep_ms(300);
    check(producer.smart.sent() - before <= 330, "about 300 in 300 ms, not one per 0.5 ms");
    check(b.arrivals().size() - b_before >= 75, "the 1.5 ms consumer is answered");
}

// Stamped by hand one per ms, as the producer above answers: the consumer of
// 1.5 ms takes one every 2 ms, evenly, not 1 and 2 ms apart in turn.
void a_rounded_period_is_a_multiple_of_the_gcd() {
    Host<2> two;
    Wire_NIC<0x33> producer;
    producer.start();
    Listener<Wire_Protocol<2>> consumer(&two.protocol, two.at(PORT_B));
    consumer.smart.subscribe(TEDS::VOLTAGE, 1500);

    typedef Smart_Data<Wire_Protocol<2>>::Response Response;
    auto respond = [&](long long ms, std::int32_t value) {
        std::vector<unsigned char> payload(sizeof(Header) + sizeof(Response));
        Header header(Ethernet::Address::BROADCAST, PORT_A, TEDS::VOLTAGE, sizeof(Response),
                      ms * 1000000, Position(250, 250));
        Response response{Smart_Data<Wire_Protocol<2>>::RESPONSE,
                          static_cast<std::int32_t>(htonl(value))};
        std::memcpy(payload.data(), &header, sizeof(header));
        std::memcpy(payload.data() + sizeof(header), &response, sizeof(response));
        sign(&payload, producer.address());
        producer.send(Ethernet::Address::BROADCAST, 0x88B5, payload.data(), payload.size());
    };
    for (int ms = 0; ms < 1200; ++ms) {
        respond(1000 + ms, ms);
    }
    respond(1000 + 1200 + 2, -1);
    auto last_in = [&] {
        auto got = consumer.arrivals();
        return !got.empty() && got.back().value == -1;
    };
    check(eventually(last_in), "the last response arrives");
    check(consumer.arrivals().size() - 1 == 600 && consumer.closest_ms() == 2,
          "one every 2 ms from 0 to 1200, none 1 ms apart");
    producer.stop();
}

// A shorter interest that comes later is answered at once, and its lease
// running out brings the period back.
void the_period_follows_the_interests() {
    typedef Smart_Data<Wire_Protocol<1>> Smart;
    Host<1> one;
    Host<2> two;
    Host<3> three;
    Listener<Wire_Protocol<1>> producer(&one.protocol, one.at(PORT_A));
    producer.smart.produce(TEDS::PRESSURE, [] { return 1; });
    Listener<Wire_Protocol<2>> slow(&two.protocol, two.at(PORT_B));
    slow.smart.subscribe(TEDS::PRESSURE, 2000000);
    check(eventually([&] { return !slow.arrivals().empty(); }), "the slow consumer is answered");
    // The producer's next answer is now 2 s away.
    unsigned int before = producer.smart.sent();
    {
        Listener<Wire_Protocol<3>> fast(&three.protocol, three.at(PORT_B));
        auto asked = std::chrono::steady_clock::now();
        fast.smart.subscribe(TEDS::PRESSURE, 100000);
        check(eventually([&] { return !fast.arrivals().empty(); }) &&
                      std::chrono::steady_clock::now() - asked < std::chrono::milliseconds(500),
              "a shorter interest is answered at once, not when the longer period runs out");
        sleep_ms(1000);
        unsigned int sent = producer.smart.sent() - before;
        check(sent >= 9 && sent <= 13, "and then every 100 ms");
    }
    sleep_ms(Smart::LEASE_MS + 300);
    before = producer.smart.sent();
    sleep_ms(2100);
    check(producer.smart.sent() - before <= 2, "once its lease runs out, back to every 2 s");
}

// An interest addressed to the vehicle's own MAC, and the answers to it, stay
// on the bus; one addressed to everyone goes out through the gateway.
void an_interest_inside_the_vehicle_never_leaves_it() {
    vehicle_key = bus_key(6);
    auto on_wire = [](std::uint32_t type) {
        unsigned int frames = 0;
        for (const std::vector<unsigned char> &frame : Wire::log()) {
            Ethernet::Header ethernet;
            Header header;
            std::memcpy(&ethernet, frame.data(), sizeof(ethernet));
            std::memcpy(&header, frame.data() + sizeof(ethernet), sizeof(header));
            frames += ethernet.src == VEHICLE && header.to() == type ? 1 : 0;
        }
        return frames;
    };
    {
        Process<1> gateway;
        Bus_Protocol<1>::synchronized();
        Bus_Protocol<1>::init(Bus_Protocol<1>::GATEWAY);
        Process<2> ecu;
        Bus_Protocol<2>::init(Bus_Protocol<2>::COMPONENT);
        Process<3> sensor;
        Bus_Protocol<3>::init(Bus_Protocol<3>::COMPONENT);
        Listener<Bus_Protocol<2>> battery(&ecu.protocol, {VEHICLE, PORT_A});
        battery.smart.produce(TEDS::VOLTAGE, [] { return 12000; });
        Listener<Bus_Protocol<3>> reader(&sensor.protocol, {VEHICLE, PORT_B});
        std::size_t before = on_wire(TEDS::VOLTAGE);

        reader.smart.subscribe(TEDS::VOLTAGE, 100000, VEHICLE);
        check(eventually([&] { return reader.arrivals().size() >= 5; }),
              "the component inside is answered");
        check(on_wire(TEDS::VOLTAGE) == before, "and neither the interest nor an answer left");

        reader.smart.subscribe(TEDS::VOLTAGE, 100000);
        check(eventually([&] { return on_wire(TEDS::VOLTAGE) > before; }),
              "asked of everyone, the interest goes out");
    }
    check(bus_is_gone(vehicle_key), "the vehicle's bus goes with its processes");
}

// ---------------------------------------------------------------- all stages

// init() returns only once the clock is synchronised: nothing a process sends
// goes out before it has the time.
void init_waits_for_the_clock() {
    vehicle_key = bus_key(4);
    {
        Process<3> component;
        Semaphore returned{0};
        std::thread booting([&] {
            Bus_Protocol<3>::init(Bus_Protocol<3>::COMPONENT);
            returned.v();
        });
        check(!returned.timed_p(300), "a component waits while the vehicle's clock is not set");
        Bus_Protocol<3>::synchronized();  // what the gateway's PTP does
        check(returned.timed_p(2000), "and goes on once it is");
        booting.join();
    }
    check(bus_is_gone(vehicle_key), "and leaves the bus");
}

// Several application threads block in receive() on one end-point: each
// message goes to exactly one of them, and stop() releases them all.
void several_threads_share_one_end_point() {
    const unsigned int MESSAGES = 200;
    const unsigned int READERS = 4;
    Host<1> one;
    Host<2> two;
    Communicator<Wire_Protocol<1>> sender(&one.protocol, one.at(PORT_A));
    Communicator<Wire_Protocol<2>> shared(&two.protocol, two.at(PORT_B));

    Semaphore lock{1};
    std::vector<unsigned int> seen(MESSAGES, 0);
    unsigned int received = 0;
    std::vector<std::thread> readers;
    for (unsigned int r = 0; r < READERS; ++r) {
        readers.emplace_back([&] {
            Message m;
            while (shared.receive(&m)) {
                unsigned int i = 0;
                std::memcpy(&i, m.data(), sizeof(i));
                lock.p();
                ++seen[i % MESSAGES];
                ++received;
                lock.v();
            }
        });
    }
    for (unsigned int i = 0; i < MESSAGES; ++i) {
        Message m(&i, sizeof(i));
        m.destination(two.nic.address(), PORT_B);
        sender.send(&m);
    }
    check(eventually([&] {
              lock.p();
              bool all = received == MESSAGES;
              lock.v();
              return all;
          }),
          "every message is read");
    shared.stop();
    for (std::thread &reader : readers) {
        reader.join();
    }
    check(std::count(seen.begin(), seen.end(), 1u) == static_cast<long>(MESSAGES),
          "each by exactly one thread, and stop() released every one of them");
}

// The drain gives up when the receive buffers run out with frames still
// waiting; the first buffer to come back wakes it for the rest.
void a_receive_pool_that_runs_out_is_woken_by_a_buffer_coming_back() {
    const unsigned int POOL = Traits<NIC<Wire_Engine<2>>>::RECEIVE_BUFFERS;
    const unsigned int FRAMES = 2 * POOL;
    Host<1> one;
    Host<2> two;
    Communicator<Wire_Protocol<1>> sender(&one.protocol, one.at(PORT_A));
    Communicator<Wire_Protocol<2>> receiver(&two.protocol, two.at(PORT_B));
    for (unsigned int i = 0; i < FRAMES; ++i) {
        Message m(&i, sizeof(i));
        m.destination(two.nic.address(), PORT_B);
        sender.send(&m);
    }
    check(eventually([&] { return two.nic.statistics().rx_packets == POOL; }),
          "with nobody reading, the drain fills the pool and stops");

    unsigned int next = 0;
    bool in_order = true;
    Message m;
    while (next < FRAMES && receiver.receive(&m)) {
        unsigned int i = 0;
        std::memcpy(&i, m.data(), sizeof(i));
        in_order &= i == next;
        ++next;
    }
    check(in_order, "reading frees buffers and the rest arrive, in order");
    check(two.nic.statistics().rx_packets == FRAMES, "and the NIC read exactly that many");
}

// What a fork shares: a counter in ordinary memory stays in the process that
// wrote it; only a shared mapping crosses. This is why the bus is in shared
// memory with pshared semaphores.
void private_memory_does_not_cross_a_process_boundary() {
    unsigned int private_counter = 0;
    void *shared = mmap(nullptr, sizeof(unsigned int), PROT_READ | PROT_WRITE,
                        MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    check(shared != MAP_FAILED, "a page mapped shared");
    unsigned int *shared_counter = static_cast<unsigned int *>(shared);
    *shared_counter = 0;

    pid_t child = fork();
    if (child == 0) {
        ++private_counter;
        ++*shared_counter;
        _exit(0);
    }
    int status = 0;
    waitpid(child, &status, 0);
    check(private_counter == 0, "what the child wrote to its own memory the parent never sees");
    check(*shared_counter == 1, "and only the shared mapping carries it across");
    munmap(shared, sizeof(unsigned int));
}

}  // namespace

int main() {
    // A change that deadlocks fails the build instead of hanging it.
    alarm(120);

    // Forks first, before any thread exists.
    private_memory_does_not_cross_a_process_boundary();
    the_local_bus_crosses_processes();
    a_full_mailbox_refuses_without_blocking();
    two_processes_writing_one_mailbox_lose_nothing();

    the_wire_formats_are_fixed();
    the_nic_pool_runs_out_and_recovers();
    a_message_crosses_with_origin_timestamp_and_position();
    an_address_reaches_what_it_names();
    the_gateway_routes_between_bus_and_wire();
    a_slave_synchronises_to_the_master();
    the_master_answers_with_its_times();
    secure("a car joining a quadrant gets that quadrant's key from its RSU, XORed with the secret",
           a_car_entering_a_quadrant_gets_the_key_from_its_rsu);
    secure("frames under another key, or altered after the MAC, are dropped and counted; a car without the key hears nothing",
           a_car_without_the_key_drops_the_quadrants_messages);
    init_waits_for_the_clock();
    several_threads_share_one_end_point();
    a_receive_pool_that_runs_out_is_woken_by_a_buffer_coming_back();
    a_producer_answers_an_interest_on_its_period();
    a_producer_that_never_reads_still_answers();
    a_type_reaches_only_who_wants_or_makes_it();
    a_consumer_drops_only_what_comes_clearly_too_soon();
    a_fine_gcd_does_not_let_the_slack_add_up();
    a_period_finer_than_a_millisecond_is_rounded_up();
    a_rounded_period_is_a_multiple_of_the_gcd();
    the_period_follows_the_interests();
    an_interest_inside_the_vehicle_never_leaves_it();
    the_producer_answers_at_the_gcd_and_each_consumer_at_its_own_period();
    an_interest_repeated_outlives_its_lease_and_reaches_a_late_producer();
    secure("a new key makes a consumer repeat its interests at once",
           a_new_key_makes_a_consumer_repeat_its_interests_at_once);

    if (failures != 0) {
        std::printf("unit tests: %u failed\n", failures);
        return 1;
    }
    std::printf("unit tests: all checks passed\n");
    return 0;
}
