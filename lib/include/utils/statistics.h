/**
 * statistics.h
 * INE5424
 *
 * The counters behind NIC::statistics(). Both the sending thread and the
 * receive thread touch them, hence the atomics.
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
    // Frames read from the wire that no protocol claimed. The receive thread
    // only starts once a protocol has attached, so the window is the one at the
    // other end: between the protocol detaching and the thread being stopped. A
    // frame that finds no free buffer is not one of these: it stays in the socket.
    std::atomic<unsigned int> rx_dropped{0};
};

#endif  // UTILS_STATISTICS_H_
