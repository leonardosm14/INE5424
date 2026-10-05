/**
 * clock.h
 * INE5424
 *
 * The logical clock the PTP layer adjusts. Its time source is the kernel's
 * CLOCK_MONOTONIC, read here and never set: synchronisation is a single signed
 * offset added on top, kept in the vehicle's shared memory so every process of
 * the vehicle reads the same corrected time. A monotonic source plus an offset
 * is what lets a correction nudge the clock without the host clock ever being
 * stepped, and the clamp below is what keeps a backward correction from handing
 * out a reading earlier than one this process already produced.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef CLOCK_H_
#define CLOCK_H_

#include <time.h>

#include "lib/include/utils/semaphore.h"

class Clock {
 public:
    // Raw kernel time, before any PTP correction. The master stamps its PTP
    // timestamps with this so its reference never depends on its own offset.
    static long long raw_now_ns() {
        timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return static_cast<long long>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
    }

    // Clamps a corrected reading so it never steps back below one already
    // returned in this process. A backward correction only stalls the clock
    // until raw time catches up; it never rewinds it. The guard is process
    // local: the offset is shared, the last value seen is not.
    static long long monotonic(long long corrected) {
        _guard.p();
        if (corrected < _last) {
            corrected = _last;
        } else {
            _last = corrected;
        }
        _guard.v();
        return corrected;
    }

 private:
    static Semaphore _guard;
    static long long _last;
};

inline Semaphore Clock::_guard{1};
inline long long Clock::_last = 0;

#endif  // CLOCK_H_
