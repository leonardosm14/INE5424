/**
 * ptp.h
 * INE5424
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef PTP_H_
#define PTP_H_

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

#include "lib/include/ethernet.h"
#include "lib/include/position.h"
#include "lib/include/utils/semaphore.h"

template <typename Channel>
class PTP {
 public:
    enum Type : unsigned char { REQUEST = 1, REPLY = 2 };
    enum State { CALIBRATING, MEASURING_DRIFT, SYNCHRONIZED };
    enum Role { SLAVE, RELAY, MASTER };

    // Host order: this frame only ever travels between our own x86_64 machines.
    // The reply names the slave it answers, since every slave hears it.
    struct Frame {
        unsigned char type;
        unsigned char target[Ethernet::ADDRESS_SIZE];
        unsigned int sequence;
        long long t1;
        long long t2;
        long long t3;
    } __attribute__((packed));

    // Spacing of the exchanges before the period is known. Far above the round
    // trip, so a reply always lands before the next request.
    static const unsigned int STARTUP_MS = 50;
    // Agreed in class as the longest a vehicle may go without synchronising,
    // whatever the drift says.
    static const long long MAX_PERIOD_NS = 5000000000LL;
    // The machine hosting a VM sometimes holds one direction of an exchange for
    // milliseconds, and the offset that exchange finds is wrong by up to half of
    // what was held. The held one is the slowest, so of a few exchanges in a
    // row the fastest is the one to correct by.
    static const unsigned int BURST = 3;

    // The master has nothing to calibrate: its clock is the reference, so the
    // agents of its machine may talk at once.
    explicit PTP(Role role)
            : _role(role),
              _state(CALIBRATING),
              _running(true),
              _sequence(0),
              _pending(0),
              _samples(0),
              _mean_delay(0),
              _since(0),
              _period_ns(STARTUP_MS * 1000000LL),
              _applied(0),
              _burst_last(0),
              _burst_replies(0),
              _fastest_offset(0),
              _fastest_delay(0) {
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
            long long median = 0;
            long long largest = 0;
            long long median_delay = 0;
            if (!_residuals.empty()) {
                std::sort(_residuals.begin(), _residuals.end());
                std::sort(_resync_delays.begin(), _resync_delays.end());
                median = _residuals[_residuals.size() / 2];
                largest = _residuals.back();
                median_delay = _resync_delays[_resync_delays.size() / 2];
            }
            std::printf("PTP vm=%u corrections=%zu median_offset_ns=%lld largest_offset_ns=%lld "
                        "median_delay_ns=%lld\n",
                        self(), _residuals.size(), median, largest, median_delay);
        }
    }

    PTP(const PTP &) = delete;
    PTP &operator=(const PTP &) = delete;

    // On the receive thread, with the kernel's time when the frame reached
    // this machine, and the position the frame was stamped with.
    void on_ptp(const Ethernet::Address &from, const Position &sender, const Frame &frame,
                long long arrival) {
        long long applied = 0;
        if (frame.type == REQUEST) {
            if (serves(sender, &applied)) {
                Frame reply = {};
                reply.type = REPLY;
                std::memcpy(reply.target, from.bytes(), Ethernet::ADDRESS_SIZE);
                reply.sequence = frame.sequence;
                reply.t1 = frame.t1;
                reply.t2 = arrival + applied;
                reply.t3 = Channel::kernel_time() + applied;
                // The master is in no quadrant. A relay answers a vehicle from
                // where it is, the quadrant they share.
                Position on;
                if (_role == RELAY) {
                    on = Channel::position();
                }
                Channel::send_ptp(&reply, sizeof(reply), on);
            }
        } else if (_role != MASTER && frame.type == REPLY &&
                   std::memcmp(frame.target, Channel::address().bytes(), Ethernet::ADDRESS_SIZE) ==
                           0) {
            apply(frame, arrival, from);
        }
    }

    State state() {
        _lock.p();
        State result = _state;
        _lock.v();
        return result;
    }

    long long mean_delay() {
        _lock.p();
        long long result = _mean_delay;
        _lock.v();
        return result;
    }

    long long period() {
        _lock.p();
        long long result = _period_ns;
        _lock.v();
        return result;
    }

 private:
    void apply(const Frame &reply, long long arrival, const Ethernet::Address &master) {
        _lock.p();
        if (reply.sequence != _pending) {
            _lock.v();
            return;  // a late reply to a request already given up on
        }
        _pending = 0;
        long long t4 = arrival + _applied;
        long long offset = ((reply.t2 - reply.t1) + (reply.t3 - t4)) / 2;
        long long delay = ((t4 - reply.t1) - (reply.t3 - reply.t2)) / 2;

        switch (_state) {
            case CALIBRATING: {
                correct(offset);
                long long previous = _mean_delay;
                ++_samples;
                _mean_delay += (delay - _mean_delay) / _samples;
                // Stable once one more sample moves the mean by less than 2%.
                if (_samples > 1 && std::llabs(_mean_delay - previous) * 50 < _mean_delay) {
                    _state = MEASURING_DRIFT;
                    _since = t4 + offset;
                }
                break;
            }
            case MEASURING_DRIFT: {
                // Half the mean delay is the most two clocks may disagree and
                // still order two frames on the shared channel the same way.
                long long elapsed = t4 - _since;
                if (std::llabs(offset) * 2 >= _mean_delay || elapsed >= MAX_PERIOD_NS) {
                    _period_ns = elapsed < MAX_PERIOD_NS ? elapsed : MAX_PERIOD_NS;
                    correct(offset);
                    _state = SYNCHRONIZED;
                    _master = master.bytes()[Ethernet::ADDRESS_SIZE - 1];
                    // The driver holds after a backward correction until the
                    // kernel's time catches up; the gate opens once it does.
                    _opens_at = Channel::now();
                }
                break;
            }
            case SYNCHRONIZED:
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
                break;
        }
        _lock.v();
        open_gate();
    }

    // How long, in ms, until the driver stops holding; 0 once the gate is open.
    unsigned int open_gate() {
        _lock.p();
        if (_opens_at == 0) {
            _lock.v();
            return 0;
        }
        long long held = _opens_at - (Channel::kernel_time() + _applied);
        if (held > 0) {
            _lock.v();
            return static_cast<unsigned int>(held / 1000000) + 1;
        }
        _opens_at = 0;
        unsigned int samples = _samples;
        long long mean_delay = _mean_delay;
        long long period = _period_ns;
        unsigned int master = _master;
        _lock.v();

        // A reading of the vehicle's clock right after it was synchronised.
        // The driver never hands out the same time twice nor goes back, so
        // every frame stamped before this reading carries a smaller time and
        // every one after it a larger: the capture analysis checks the
        // vehicle's first application frame against it.
        std::printf("PTP vm=%u synchronized samples=%u delay_ns=%lld period_ms=%lld at_ns=%lld "
                    "master=%u\n",
                    self(), samples, mean_delay, period / 1000000, Channel::now(), master);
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
            request.t1 = Channel::kernel_time() + _applied;
            _lock.v();

            Channel::send_ptp(&request, sizeof(request), asking_position());
            unsigned int held = open_gate();
            if (held > 0 && held < wait) {
                wait = held;
            }
            if (_wake.timed_p(wait)) {
                return;  // the destructor posted
            }
        }
    }

    // Under _lock: t1 and t4 are read against the corrections made so far.
    void correct(long long offset) {
        Channel::adjust_clock(offset);
        _applied += offset;
    }

    // Whether to answer a request stamped with this position, and the
    // corrections to answer on. The master answers everyone; a relay only the
    // vehicles, which are somewhere on the grid, and once it keeps the master's
    // time.
    bool serves(const Position &sender, long long *applied) {
        _lock.p();
        *applied = _applied;
        bool serving = _role == MASTER ||
                       (_role == RELAY && sender.on_grid() && _state == SYNCHRONIZED);
        _lock.v();
        return serving;
    }

    // A vehicle asks from where it is. A relay asks the master, which is in no
    // quadrant.
    Position asking_position() {
        if (_role == RELAY) {
            return Position();
        }
        return Channel::position();
    }

    static unsigned int self() {
        return Channel::address().bytes()[Ethernet::ADDRESS_SIZE - 1];
    }

    const Role _role;
    Semaphore _lock{1};
    Semaphore _wake{0};
    std::thread _thread;

    State _state;
    bool _running;
    // The driver's time when the gate is to open, 0 when it is not waiting.
    long long _opens_at = 0;
    unsigned int _master = 0;
    unsigned int _sequence;
    unsigned int _pending;
    unsigned int _samples;
    long long _mean_delay;
    long long _since;
    long long _period_ns;
    long long _applied;
    // The request that closes the current burst, and the fastest of its
    // exchanges so far. A burst whose closing reply is lost carries its fastest
    // into the next one.
    unsigned int _burst_last;
    unsigned int _burst_replies;
    long long _fastest_offset;
    long long _fastest_delay;
    // How far the clock had moved from the master's at each correction once
    // synchronised, and the one-way delay those same exchanges measured,
    // reported when the PTP stops.
    std::vector<long long> _residuals;
    std::vector<long long> _resync_delays;
};

#endif  // PTP_H_
