/**
 * statistics.h
 * INE5424
 *
 * Performance statistics and timing utilities.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef UTILS_STATISTICS_H_
#define UTILS_STATISTICS_H_

#include <time.h>

#include <atomic>
#include <climits>

// Counters may be updated from both the owner's thread (tx) and the
// transport's notification thread (rx), hence the atomics.
struct Statistics {
    std::atomic<unsigned int> tx_packets{0};
    std::atomic<unsigned int> tx_bytes{0};
    std::atomic<unsigned int> rx_packets{0};
    std::atomic<unsigned int> rx_bytes{0};
};

// Get monotonic time in nanoseconds
inline unsigned long long now_ns() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<unsigned long long>(ts.tv_sec) * 1000000000ULL +
           static_cast<unsigned long long>(ts.tv_nsec);
}

inline unsigned long long now_us() {
    return now_ns() / 1000ULL;
}
inline unsigned long long now_ms() {
    return now_ns() / 1000000ULL;
}

// Simple timer for measuring operation duration
class Timer {
 public:
    Timer() : _start(0), _end(0) {
    }
    explicit Timer(const char *label) : _label(label), _start(0), _end(0) {
    }

    void start() {
        _start = now_ns();
    }
    void stop() {
        _end = now_ns();
    }

    unsigned long long elapsed_ns() const {
        return _end - _start;
    }
    double elapsed_us() const {
        return elapsed_ns() / 1000.0;
    }
    double elapsed_ms() const {
        return elapsed_ns() / 1000000.0;
    }

    const char *label() const {
        return _label;
    }

 private:
    const char *_label = nullptr;
    unsigned long long _start;
    unsigned long long _end;
};

struct Rtt_Stats {
    unsigned int count = 0;
    unsigned long long sum_ns = 0;
    unsigned long long min_ns = ULLONG_MAX;
    unsigned long long max_ns = 0;

    void record(unsigned long long rtt_ns) {
        count++;
        sum_ns += rtt_ns;
        if (rtt_ns < min_ns)
            min_ns = rtt_ns;
        if (rtt_ns > max_ns)
            max_ns = rtt_ns;
    }

    void record_from_timer(const Timer &t) {
        record(t.elapsed_ns());
    }

    void reset() {
        count = 0;
        sum_ns = 0;
        min_ns = ULLONG_MAX;
        max_ns = 0;
    }

    double average_ns() const {
        return count > 0 ? sum_ns / static_cast<double>(count) : 0.0;
    }
    double average_us() const {
        return average_ns() / 1000.0;
    }
    double average_ms() const {
        return average_ns() / 1000000.0;
    }

    double min_us() const {
        return min_ns / 1000.0;
    }
    double max_us() const {
        return max_ns / 1000.0;
    }
};

#endif  // UTILS_STATISTICS_H_
