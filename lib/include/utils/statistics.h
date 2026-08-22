/**
 * statistics.h
 * INE5424
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef UTILS_STATISTICS_H_
#define UTILS_STATISTICS_H_

#include <atomic>

// Counters may be updated from both the owner's thread (tx) and the
// transport's notification thread (rx), hence the atomics.
struct Statistics {
    std::atomic<unsigned int> tx_packets{0};
    std::atomic<unsigned int> tx_bytes{0};
    std::atomic<unsigned int> rx_packets{0};
    std::atomic<unsigned int> rx_bytes{0};
};

// Running average/min/max over round-trip latency samples (in milliseconds),
// e.g. for an application-level ping/pong probe. Not thread-safe: assumes
// samples are all recorded from a single thread, which holds for a NIC
// observer's update() (Engine only ever calls it from its own dedicated
// notification thread).
struct Rtt_Stats {
    unsigned int count = 0;
    double sum_ms = 0;
    double min_ms = 0;
    double max_ms = 0;

    void record(double rtt_ms) {
        if (count == 0 || rtt_ms < min_ms) {
            min_ms = rtt_ms;
        }
        if (rtt_ms > max_ms) {
            max_ms = rtt_ms;
        }
        sum_ms += rtt_ms;
        count++;
    }

    double average_ms() const {
        return count > 0 ? sum_ms / count : 0.0;
    }
};

#endif  // UTILS_STATISTICS_H_
