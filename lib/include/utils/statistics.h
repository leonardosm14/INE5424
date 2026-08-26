/**
 * statistics.h
 * INE5424
 *
 * The counters behind NIC::statistics(). The sending thread and the receive
 * thread both touch them, hence the atomics.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef UTILS_STATISTICS_H_
#define UTILS_STATISTICS_H_

#include <atomic>

struct Statistics {
    std::atomic<unsigned int> tx_packets{0};
    std::atomic<unsigned int> tx_bytes{0};
    std::atomic<unsigned int> tx_errors{0};
    std::atomic<unsigned int> rx_packets{0};
    std::atomic<unsigned int> rx_bytes{0};
    // Frames that arrived with an ethertype no protocol had registered for. A
    // frame that found no free buffer is not counted here: it stays in the socket.
    std::atomic<unsigned int> rx_dropped{0};
    // Reads that failed on the socket, as opposed to finding it empty. The
    // receive thread has no way to report a fault upwards, so it counts it here.
    std::atomic<unsigned int> rx_errors{0};
};

#endif  // UTILS_STATISTICS_H_
