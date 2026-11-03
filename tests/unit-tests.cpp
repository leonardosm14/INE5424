/**
 * unit-tests.cpp
 * INE5424
 *
 * The library on the host, stage by stage. Every NIC runs on a stand-in engine,
 * Wire (an in-process network), or on the real Local_Bus; the VM's clock and
 * GPS are replaced by the host's through Traits.
 */

#include <sys/sem.h>
#include <sys/shm.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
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

// An in-process network: a frame one member sends reaches every other member.
// Everything sent is also logged for the tests to inspect.
class Wire {
 public:
    static std::vector<std::vector<unsigned char>> log() {
        std::lock_guard<std::mutex> lock(mutex());
        return sent();
    }

 protected:
    explicit Wire(unsigned char host) : _address(0x02, 0, 0, 0, 0, host) {
        std::lock_guard<std::mutex> lock(mutex());
        members().push_back(this);
    }

    ~Wire() {
        std::lock_guard<std::mutex> lock(mutex());
        for (auto it = members().begin(); it != members().end(); ++it) {
            if (*it == this) {
                members().erase(it);
                break;
            }
        }
    }

    int send(const void *frame, unsigned int size) {
        const unsigned char *bytes = static_cast<const unsigned char *>(frame);
        std::lock_guard<std::mutex> lock(mutex());
        sent().emplace_back(bytes, bytes + size);
        for (Wire *member : members()) {
            if (member != this) {
                member->_inbox.emplace_back(bytes, bytes + size);
                member->_arrival.v();
            }
        }
        return static_cast<int>(size);
    }

    int receive(void *frame, unsigned int size) {
        std::lock_guard<std::mutex> lock(mutex());
        if (_inbox.empty()) {
            return 0;
        }
        unsigned int length = std::min<std::size_t>(_inbox.front().size(), size);
        std::memcpy(frame, _inbox.front().data(), length);
        _inbox.pop_front();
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

 private:
    static std::mutex &mutex() {
        static std::mutex m;
        return m;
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

// A frame as another machine would put it on the wire.
std::vector<unsigned char> frame_from(unsigned short from, unsigned short to, Position position,
                                      char letter) {
    std::vector<unsigned char> payload(sizeof(Header) + 1);
    Header header(Ethernet::Address::BROADCAST, from, to, 1, 0, position);
    std::memcpy(payload.data(), &header, sizeof(header));
    payload[sizeof(Header)] = static_cast<unsigned char>(letter);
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
                                      0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C};
    check(sizeof(Header) == sizeof(expected) && std::memcmp(wire, expected, sizeof(wire)) == 0,
          "the protocol header is host, ports, size, position and timestamp in network order");
    check(header.from() == 0x01020304 && header.to() == 0x05060708 &&
                  header.timestamp() == 0x15161718191A1B1CLL &&
                  header.position() == Position(0x1112, 0x1314),
          "and reads back the same");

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
            std::vector<unsigned char> payload = frame_from(PORT_B, PORT_A, from, letter);
            other.send(Ethernet::Address::BROADCAST, 0x88B5, payload.data(), payload.size());
        };
        inject(Position(750, 250), 'X');  // quadrant 2
        inject(Position(1500, 1500), 'Z');  // off the grid
        inject(Position(), 'N');  // no position: the central RSU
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
        check(heard == "NW", "only frames from the vehicle's quadrant, or from none, get in");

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

    static long long master() {
        return truth + truth / 10000 + AHEAD;
    }
    static void synchronized() {
        opened.v();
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
        if (slave == nullptr) {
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
    static void synchronized() {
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

// ---------------------------------------------------------------------- P5

// A Smart_Data with a thread that keeps reading it, recording arrivals.
template <typename P>
class Agent {
 public:
    struct Arrival {
        std::uint32_t type;
        std::int32_t value;
        std::chrono::steady_clock::time_point at;
    };

    Agent(P *protocol, typename P::Address address) : smart(protocol, address) {
        _reader = std::thread([this] {
            typename Smart_Data<P>::Reading reading;
            while (smart.receive(&reading)) {
                std::lock_guard<std::mutex> lock(_mutex);
                _arrivals.push_back(
                        Arrival{reading.type, reading.value, std::chrono::steady_clock::now()});
            }
        });
    }

    ~Agent() {
        smart.stop();
        _reader.join();
    }

    std::vector<Arrival> arrivals() {
        std::lock_guard<std::mutex> lock(_mutex);
        return _arrivals;
    }

    Smart_Data<P> smart;

 private:
    std::mutex _mutex;
    std::vector<Arrival> _arrivals;
    std::thread _reader;
};

void a_producer_answers_an_interest_on_its_period() {
    Host<1> one;
    Host<2> two;
    Agent<Wire_Protocol<1>> producer(&one.protocol, one.at(PORT_A));
    producer.smart.produce(TEDS::TEMPERATURE, [] { return -7; });
    producer.smart.produce(TEDS::DISTANCE, [] { return 300; });
    Agent<Wire_Protocol<2>> consumer(&two.protocol, two.at(PORT_B));

    consumer.smart.subscribe(TEDS::VELOCITY, 100000);
    sleep_ms(400);
    check(producer.smart.sent() == 0 && consumer.arrivals().empty(),
          "nobody asked for what it produces, so it sends nothing");

    consumer.smart.subscribe(TEDS::TEMPERATURE, 100000);
    sleep_ms(1050);
    auto got = consumer.arrivals();
    check(got.size() >= 8 && got.size() <= 13, "asked every 100 ms, it answers about 10 times");
    bool right = true;
    bool on_time = true;
    for (std::size_t i = 0; i < got.size(); ++i) {
        right &= got[i].type == TEDS::TEMPERATURE && got[i].value == -7;
        if (i > 0) {
            on_time &= got[i].at - got[i - 1].at < std::chrono::milliseconds(150);
        }
    }
    check(right, "only in the type asked for, with the value read");
    check(on_time, "never more than a period and a half apart");
}

void two_interests_are_answered_at_the_shorter_period() {
    Host<1> one;
    Host<2> two;
    Host<3> three;
    Agent<Wire_Protocol<1>> producer(&one.protocol, one.at(PORT_A));
    producer.smart.produce(TEDS::PRESSURE, [] { return 1; });
    Agent<Wire_Protocol<2>> slow(&two.protocol, two.at(PORT_B));
    Agent<Wire_Protocol<3>> fast(&three.protocol, three.at(PORT_B));

    slow.smart.subscribe(TEDS::PRESSURE, 500000);
    sleep_ms(1050);
    std::size_t alone = slow.arrivals().size();
    check(alone >= 2 && alone <= 4, "every 500 ms is about twice a second");

    fast.smart.subscribe(TEDS::PRESSURE, 100000);
    sleep_ms(200);
    std::size_t before = slow.arrivals().size();
    sleep_ms(1000);
    check(slow.arrivals().size() - before >= 8,
          "once another asks every 100 ms, both are answered that often");
}

void a_producer_forgets_an_interest_not_repeated() {
    Host<1> one;
    Host<2> two;
    Agent<Wire_Protocol<1>> producer(&one.protocol, one.at(PORT_A));
    producer.smart.produce(TEDS::VOLTAGE, [] { return 12000; });
    {
        Agent<Wire_Protocol<2>> consumer(&two.protocol, two.at(PORT_B));
        consumer.smart.subscribe(TEDS::VOLTAGE, 100000);
        sleep_ms(2 * Smart_Data<Wire_Protocol<2>>::RENEW_MS + 200);
        check(consumer.arrivals().size() >= 18, "a consumer that renews keeps being answered");
    }
    sleep_ms(Smart_Data<Wire_Protocol<1>>::LEASE_MS + 300);
    unsigned int settled = producer.smart.sent();
    sleep_ms(500);
    check(producer.smart.sent() == settled, "once it is gone, the lease runs out and it stops");
}

}  // namespace

int main() {
    // A change that deadlocks fails the build instead of hanging it.
    alarm(120);

    // Forks first, before any thread exists.
    the_local_bus_crosses_processes();
    a_full_mailbox_refuses_without_blocking();

    the_wire_formats_are_fixed();
    the_nic_pool_runs_out_and_recovers();
    a_message_crosses_with_origin_timestamp_and_position();
    an_address_reaches_what_it_names();
    the_gateway_routes_between_bus_and_wire();
    a_slave_synchronises_to_the_master();
    the_master_answers_with_its_times();
    a_producer_answers_an_interest_on_its_period();
    two_interests_are_answered_at_the_shorter_period();
    a_producer_forgets_an_interest_not_repeated();

    if (failures != 0) {
        std::printf("unit tests: %u failed\n", failures);
        return 1;
    }
    std::printf("unit tests: all checks passed\n");
    return 0;
}
