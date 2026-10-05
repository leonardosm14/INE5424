/**
 * ptp.h
 * INE5424
 *
 * Simplified PTP (IEEE 1588) inside the project's own Protocol, run by the
 * vehicle's gateway on a reserved port the Communicators never see. The vehicle
 * that wants the time asks for it; the master answers. Four timestamps give
 *
 *   offset = ((t2 - t1) + (t3 - t4)) / 2   added to the slave's clock offset
 *   delay  = ((t4 - t1) - (t3 - t2)) / 2   one-way message time
 *
 * Every timestamp is synchronised time (kernel monotonic clock + shared offset),
 * so the master's own clock is the reference. When the master stops answering,
 * the slave with the lowest MAC is the first to run out of patience and takes
 * over; the others then find it answering. No election, just staggered timeouts.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef PTP_H_
#define PTP_H_

#include <cstdio>
#include <cstring>
#include <functional>
#include <thread>

#include "lib/include/clock.h"
#include "lib/include/ethernet.h"
#include "lib/include/protocol.h"
#include "lib/include/utils/semaphore.h"

class PTP : public PTP_Handler {
 public:
    typedef std::function<int(const void *, unsigned int)> Send;
    typedef std::function<long long()> Offset;
    typedef std::function<void(long long)> Adjust;

    enum Type : unsigned char { REQUEST = 1, REPLY = 2 };

    // Host order: this frame only ever travels between our own x86_64 vehicles.
    struct Frame {
        unsigned char type;
        unsigned char origin[6];
        unsigned char target[6];
        unsigned int sequence;
        long long t1;
        long long t2;
        long long t3;
    } __attribute__((packed));

    PTP(bool master, const Ethernet::Address &self, Send send, Offset offset, Adjust adjust)
            : _master(master),
              _self(self),
              _send(std::move(send)),
              _offset(std::move(offset)),
              _adjust(std::move(adjust)),
              _running(false),
              _sequence(0),
              _pending(false),
              _pending_sequence(0),
              _silent_ms(0),
              _samples(0),
              _sum_delay_ns(0),
              _sum_offset_ns(0) {
    }

    ~PTP() {
        stop();
    }

    PTP(const PTP &) = delete;
    PTP &operator=(const PTP &) = delete;

    // The master only answers, from the receive thread. A slave drives the
    // exchange from a thread of its own.
    void start() {
        _lock.p();
        bool run = !_running && !_master;
        _running = true;
        _lock.v();
        if (run) {
            _thread = std::thread(&PTP::ask_loop, this);
        }
    }

    void stop() {
        _lock.p();
        _running = false;
        _lock.v();
        _wake.v();
        if (_thread.joinable()) {
            _thread.join();
        }
    }

    bool master() {
        _lock.p();
        bool result = _master;
        _lock.v();
        return result;
    }

    // On the receive thread, with the arrival instant taken before any dispatch.
    void on_ptp(const void *payload, unsigned int size, long long recv_raw_ns) override {
        if (size < sizeof(Frame)) {
            return;
        }
        Frame frame;
        std::memcpy(&frame, payload, sizeof(frame));
        if (master()) {
            answer(frame, recv_raw_ns);
        } else {
            apply(frame, recv_raw_ns);
        }
    }

 private:
    // The first requests come fast so the library calibrates at start-up, and
    // the half-life of a message is known before any application traffic.
    static const unsigned int CALIBRATION = 8;
    static const unsigned int FAST_MS = 50;
    static const unsigned int STEADY_MS = 1000;
    // Silence before taking over. The MAC's last byte staggers it by more than
    // a request period, so the lowest surviving vehicle takes over alone and the
    // next one hears it answer before its own patience runs out.
    static const unsigned int PATIENCE_MS = 3000;
    static const unsigned int STAGGER_MS = 2000;

    long long now_ns() {
        return Clock::raw_now_ns() + _offset();
    }

    void answer(const Frame &request, long long recv_raw_ns) {
        if (request.type != REQUEST) {
            return;
        }
        Frame reply = {};
        reply.type = REPLY;
        std::memcpy(reply.origin, _self.bytes(), 6);
        std::memcpy(reply.target, request.origin, 6);
        reply.sequence = request.sequence;
        reply.t1 = request.t1;
        reply.t2 = recv_raw_ns + _offset();
        reply.t3 = now_ns();
        _send(&reply, sizeof(reply));
    }

    void apply(const Frame &reply, long long recv_raw_ns) {
        if (reply.type != REPLY || std::memcmp(reply.target, _self.bytes(), 6) != 0) {
            return;
        }
        long long t4 = recv_raw_ns + _offset();

        _lock.p();
        bool expected = _pending && reply.sequence == _pending_sequence;
        _pending = false;
        _silent_ms = 0;
        _lock.v();
        if (!expected) {
            return;
        }

        long long offset = ((reply.t2 - reply.t1) + (reply.t3 - t4)) / 2;
        long long delay = ((t4 - reply.t1) - (reply.t3 - reply.t2)) / 2;
        _adjust(offset);

        _lock.p();
        ++_samples;
        _sum_delay_ns += delay;
        _sum_offset_ns += offset;
        if (reply.origin[5] != _leader) {
            _leader = reply.origin[5];
            std::printf("PTP vm=%u follows vm=%u\n", _self.bytes()[5], _leader);
        }
        if (_samples == CALIBRATION) {
            std::printf("PTP vm=%u half_life_us=%lld first_offset_us=%lld\n", _self.bytes()[5],
                        _sum_delay_ns / CALIBRATION / 1000, _sum_offset_ns / CALIBRATION / 1000);
        }
        _lock.v();
    }

    void ask_loop() {
        for (;;) {
            Frame request = {};
            request.type = REQUEST;
            std::memcpy(request.origin, _self.bytes(), 6);

            _lock.p();
            if (!_running) {
                _lock.v();
                return;
            }
            request.sequence = ++_sequence;
            _pending = true;
            _pending_sequence = request.sequence;
            unsigned int wait = (_samples < CALIBRATION) ? FAST_MS : STEADY_MS;
            _lock.v();

            request.t1 = now_ns();
            _send(&request, sizeof(request));

            if (_wake.timed_p(wait)) {
                return;  // stop() posted
            }

            _lock.p();
            if (_pending) {
                _silent_ms += wait;
            }
            if (_silent_ms >= PATIENCE_MS + STAGGER_MS * _self.bytes()[5]) {
                _master = true;
                _lock.v();
                std::printf("PTP vm=%u took over as master\n", _self.bytes()[5]);
                return;
            }
            _lock.v();
        }
    }

    bool _master;
    Ethernet::Address _self;
    Send _send;
    Offset _offset;
    Adjust _adjust;

    Semaphore _lock{1};
    Semaphore _wake{0};
    std::thread _thread;
    bool _running;

    unsigned int _sequence;
    bool _pending;
    unsigned int _pending_sequence;
    unsigned int _silent_ms;
    unsigned int _samples;
    unsigned char _leader = 0;
    long long _sum_delay_ns;
    long long _sum_offset_ns;
};

#endif  // PTP_H_