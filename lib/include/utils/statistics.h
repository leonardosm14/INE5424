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

#endif  // UTILS_STATISTICS_H_
