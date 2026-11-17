/**
 * ptp.h
 * INE5424
 *
 * Simplified PTP (IEEE 1588). The central RSU is the master; each quadrant's
 * RSU is a relay, slave of the master and master of its quadrant's vehicles;
 * each vehicle's gateway is a slave. The slave asks, and with four timestamps
 *
 *   offset = ((t2 - t1) + (t3 - t4)) / 2   added to the slave's clock
 *   delay  = ((t4 - t1) - (t3 - t2)) / 2
 *
 * t1..t4 are taken on the kernel's time plus this PTP's own corrections, since
 * the clock driver holds still after a backward correction.
 *
 * A slave goes CALIBRATING (correcting until the mean delay settles), then
 * MEASURING_DRIFT (until the clock drifts half the delay, or MAX_PERIOD), and
 * then SYNCHRONIZED, resynchronising every period by the fastest of a burst.
 * Only then are the machine's agents let through.
 *
 * It also hands out the keys. Each RSU draws one for its quadrant; a vehicle
 * whose GPS quadrant is not the one it holds a key for sends JOIN, and the
 * RSU answers KEY with its key XORed with the fleet's secret.
 */

#ifndef PTP_H_
#define PTP_H_

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <thread>
#include <vector>

#include "lib/include/ethernet.h"
#include "lib/include/position.h"
#include "lib/include/utils/semaphore.h"

template <typename Channel>
class PTP {
 public:
    enum Type : unsigned char { REQUEST = 1, REPLY = 2, JOIN = 3, KEY = 4 };
    enum State { CALIBRATING, MEASURING_DRIFT, SYNCHRONIZED };
    enum Role { SLAVE, RELAY, MASTER };

    // Host order: it only travels between our own x86-64 machines.
    struct Frame {
        unsigned char type;
        unsigned char target[Ethernet::ADDRESS_SIZE];  // the slave a reply or key answers
        unsigned int sequence;
        long long t1;
        long long t2;
        long long t3;
        unsigned long long key;  // sealed with the secret
    } __attribute__((packed));

    static constexpr unsigned int STARTUP_MS = 50;
    static constexpr unsigned int JOIN_MS = 100;
    static constexpr long long MAX_PERIOD_NS = 5000000000LL;
    // The host sometimes holds one direction of an exchange; the fastest of a
    // burst is the one to trust.
    static constexpr unsigned int BURST = 3;

    explicit PTP(Role role) : _role(role) {
        if (_role != MASTER) {
            _secret = Channel::Secret::value();
        }
        if (_role == RELAY) {
            std::random_device random;
            _key = static_cast<unsigned long long>(random()) << 32 | random();
            Channel::keyed(_key);
        }
        if (_role == MASTER) {
            Channel::synchronized();
        } else {
            _thread = std::thread(&PTP::ask_loop, this);
        }
    }

    ~PTP() {
        _lock.p();
        _running = false;
        _lock.v();
        _wake.v();
        if (_thread.joinable()) {
            _thread.join();
            report();
        }
    }

    PTP(const PTP &) = delete;
    PTP &operator=(const PTP &) = delete;

    // On the receive thread; `arrival` is the kernel's time the frame came in.
    void on_ptp(const Ethernet::Address &from, const Position &sender, const Frame &frame,
                long long arrival) {
        long long applied = 0;
        if (frame.type == REQUEST && serves(sender, &applied)) {
            Frame reply = {};
            reply.type = REPLY;
            std::memcpy(reply.target, from.bytes(), Ethernet::ADDRESS_SIZE);
            reply.sequence = frame.sequence;
            reply.t1 = frame.t1;
            reply.t2 = arrival + applied;
            reply.t3 = Channel::Clock::kernel() + applied;
            // The master is in no quadrant; a relay answers from its own.
            Position on;
            if (_role == RELAY) {
                on = Channel::GPS::position();
            }
            Channel::send_ptp(&reply, sizeof(reply), on);
        } else if (frame.type == REPLY && _role != MASTER && for_me(frame)) {
            apply(frame, arrival, from);
        } else if (frame.type == JOIN && _role == RELAY && sender.on_grid()) {
            Frame grant = {};
            grant.type = KEY;
            std::memcpy(grant.target, from.bytes(), Ethernet::ADDRESS_SIZE);
            grant.key = _key ^ _secret;
            Channel::send_ptp(&grant, sizeof(grant), Channel::GPS::position());
        } else if (frame.type == KEY && _role == SLAVE && for_me(frame)) {
            take(frame.key ^ _secret, sender.quadrant(), from);
        }
    }

    State state() {
        _lock.p();
        State state = _state;
        _lock.v();
        return state;
    }

    long long mean_delay() {
        _lock.p();
        long long delay = _mean_delay;
        _lock.v();
        return delay;
    }

    long long period() {
        _lock.p();
        long long period = _period_ns;
        _lock.v();
        return period;
    }

 private:
    static bool for_me(const Frame &frame) {
        return std::memcmp(frame.target, Channel::address().bytes(), Ethernet::ADDRESS_SIZE) == 0;
    }

    void take(unsigned long long key, short quadrant, const Ethernet::Address &rsu) {
        _lock.p();
        bool known = quadrant == _quadrant;
        _quadrant = quadrant;
        _lock.v();
        if (known) {
            return;  // the same quadrant again: a repeated JOIN answered twice
        }
        Channel::keyed(key);
        std::printf("PTP vm=%u joined quad=%d rsu=%u\n", self(), quadrant,
                    rsu.bytes()[Ethernet::ADDRESS_SIZE - 1]);
    }

    // A vehicle without the key of the quadrant it is in asks for it.
    void join() {
        Position here = Channel::GPS::position();
        _lock.p();
        bool missing = here.quadrant() != _quadrant;
        _lock.v();
        if (missing) {
            Frame join = {};
            join.type = JOIN;
            Channel::send_ptp(&join, sizeof(join), here);
        }
    }

    // Waits `ms`, or less if stopped (true); a slave keeps joining meanwhile.
    bool pause(unsigned int ms) {
        for (;;) {
            if (_role == SLAVE) {
                join();
            }
            unsigned int slice = std::min(ms, JOIN_MS);
            if (_wake.timed_p(slice)) {
                return true;
            }
            if (ms <= slice) {
                return false;
            }
            ms -= slice;
        }
    }

    void apply(const Frame &reply, long long arrival, const Ethernet::Address &master) {
        _lock.p();
        if (reply.sequence != _pending) {
            _lock.v();
            return;  // the answer to a request already given up on
        }
        _pending = 0;
        long long t4 = arrival + _applied;
        long long offset = ((reply.t2 - reply.t1) + (reply.t3 - t4)) / 2;
        long long delay = ((t4 - reply.t1) - (reply.t3 - reply.t2)) / 2;

        if (_state == CALIBRATING) {
            correct(offset);
            long long previous = _mean_delay;
            ++_samples;
            _mean_delay += (delay - _mean_delay) / _samples;
            // Settled once a sample moves the mean by less than 2%.
            if (_samples > 1 && std::llabs(_mean_delay - previous) * 50 < _mean_delay) {
                _state = MEASURING_DRIFT;
                _since = t4 + offset;
            }
        } else if (_state == MEASURING_DRIFT) {
            long long elapsed = t4 - _since;
            if (std::llabs(offset) * 2 >= _mean_delay || elapsed >= MAX_PERIOD_NS) {
                _period_ns = std::min(elapsed, MAX_PERIOD_NS);
                correct(offset);
                _state = SYNCHRONIZED;
                _master = master.bytes()[Ethernet::ADDRESS_SIZE - 1];
                _opens_at = Channel::Clock::now();
            }
        } else {
            if (_burst_replies == 0 || delay < _fastest_delay) {
                _fastest_offset = offset;
                _fastest_delay = delay;
            }
            ++_burst_replies;
            if (reply.sequence == _burst_last) {
                correct(_fastest_offset);
                _residuals.push_back(std::llabs(_fastest_offset));
                _resync_delays.push_back(_fastest_delay);
                _burst_replies = 0;
            }
        }
        _lock.v();
        open_gate();
    }

    // The gate opens once the driver no longer holds the clock, so nothing is
    // stamped with a frozen time. Returns how many ms are left, 0 when open.
    unsigned int open_gate() {
        _lock.p();
        if (_opens_at == 0) {
            _lock.v();
            return 0;
        }
        long long held = _opens_at - (Channel::Clock::kernel() + _applied);
        if (held > 0) {
            _lock.v();
            return static_cast<unsigned int>(held / 1000000) + 1;
        }
        _opens_at = 0;
        unsigned int samples = _samples;
        long long delay = _mean_delay;
        long long period = _period_ns;
        unsigned int master = _master;
        _lock.v();

        // The capture analysis checks the first application frame against at_ns.
        std::printf("PTP vm=%u synchronized samples=%u delay_ns=%lld period_ms=%lld at_ns=%lld "
                    "master=%u\n",
                    self(), samples, delay, period / 1000000, Channel::Clock::now(), master);
        Channel::synchronized();
        return 0;
    }

    void ask_loop() {
        unsigned int in_burst = 0;
        for (;;) {
            Frame request = {};
            request.type = REQUEST;

            _lock.p();
            if (!_running) {
                _lock.v();
                return;
            }
            request.sequence = ++_sequence;
            _pending = request.sequence;
            unsigned int wait = static_cast<unsigned int>(_period_ns / 1000000);
            if (_state == SYNCHRONIZED) {
                if (++in_burst < BURST) {
                    wait = STARTUP_MS;
                } else {
                    in_burst = 0;
                    _burst_last = request.sequence;
                }
            }
            request.t1 = Channel::Clock::kernel() + _applied;
            _lock.v();

            Channel::send_ptp(&request, sizeof(request), asking_position());
            unsigned int held = open_gate();
            if (held > 0 && held < wait) {
                wait = held;
            }
            if (pause(wait)) {
                return;
            }
        }
    }

    void correct(long long offset) {
        Channel::Clock::adjust(offset);
        _applied += offset;
    }

    // The master answers everyone; a relay only vehicles, once synchronised.
    bool serves(const Position &sender, long long *applied) {
        _lock.p();
        *applied = _applied;
        bool serving = _role == MASTER ||
                       (_role == RELAY && sender.on_grid() && _state == SYNCHRONIZED);
        _lock.v();
        return serving;
    }

    // A relay asks the master, which only hears frames with no position.
    Position asking_position() {
        if (_role == RELAY) {
            return Position();
        }
        return Channel::GPS::position();
    }

    void report() {
        long long median = 0;
        long long largest = 0;
        long long delay = 0;
        if (!_residuals.empty()) {
            std::sort(_residuals.begin(), _residuals.end());
            std::sort(_resync_delays.begin(), _resync_delays.end());
            median = _residuals[_residuals.size() / 2];
            largest = _residuals.back();
            delay = _resync_delays[_resync_delays.size() / 2];
        }
        std::printf("PTP vm=%u corrections=%zu median_offset_ns=%lld largest_offset_ns=%lld "
                    "median_delay_ns=%lld\n",
                    self(), _residuals.size(), median, largest, delay);
    }

    static unsigned int self() {
        return Channel::address().bytes()[Ethernet::ADDRESS_SIZE - 1];
    }

    const Role _role;
    Semaphore _lock{1};
    Semaphore _wake{0};
    std::thread _thread;

    State _state = CALIBRATING;
    bool _running = true;
    unsigned int _sequence = 0;
    unsigned int _pending = 0;
    unsigned int _samples = 0;
    long long _mean_delay = 0;
    long long _since = 0;
    long long _period_ns = STARTUP_MS * 1000000LL;
    long long _applied = 0;
    long long _opens_at = 0;  // driver time at which the gate opens; 0 when not waiting
    unsigned int _master = 0;
    unsigned long long _secret = 0;
    unsigned long long _key = 0;
    short _quadrant = Position::NO_QUADRANT;  // whose key a slave holds
    unsigned int _burst_last = 0;
    unsigned int _burst_replies = 0;
    long long _fastest_offset = 0;
    long long _fastest_delay = 0;
    std::vector<long long> _residuals;
    std::vector<long long> _resync_delays;
};

#endif  // PTP_H_
