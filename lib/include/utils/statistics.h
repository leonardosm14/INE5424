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
    // Frames read from the wire that no protocol claimed. With a socket bound
    // to a single ethertype, as the production Engine binds it, the only window
    // is at the far end: between the protocol detaching and the thread being
    // stopped. A transport that hands up other ethertypes lands here directly,
    // which is what the unit tests do on purpose. A frame that finds no free
    // buffer is not one of these: it stays in the socket. Neither is one the
    // protocol accepted and no end-point wanted - that one is counted here as
    // received, and the protocol returns it to the pool.
    std::atomic<unsigned int> rx_dropped{0};
    // Reads that failed on the socket itself, as opposed to finding it empty.
    // The receive thread cannot report a fault upwards - there is no error path
    // in the specified API - so it counts it where statistics() can be read.
    std::atomic<unsigned int> rx_errors{0};
};

#endif  // UTILS_STATISTICS_H_
