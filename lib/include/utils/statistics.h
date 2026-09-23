/**
 * statistics.h
 * INE5424
 *
 * The counters behind NIC::statistics(). The sending thread and the receive
 * thread both touch them, so each update takes the semaphore-backed mutex.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef UTILS_STATISTICS_H_
#define UTILS_STATISTICS_H_

#include "lib/include/utils/semaphore.h"

class Statistics {
 public:
    unsigned int tx_packets = 0;
    unsigned int tx_bytes = 0;
    unsigned int tx_errors = 0;
    unsigned int rx_packets = 0;
    unsigned int rx_bytes = 0;
    // Frames that arrived with an ethertype no protocol had registered for. A
    // frame that found no free buffer is not counted here: it stays in the Engine.
    unsigned int rx_dropped = 0;
    // Reads the Engine reported as failed, as opposed to finding nothing. The
    // receive thread has no way to report a fault upwards, so it counts it here.
    unsigned int rx_errors = 0;

    void tx_ok(unsigned int bytes) {
        _mutex.p();
        ++tx_packets;
        tx_bytes += bytes;
        _mutex.v();
    }

    void tx_fail() {
        _mutex.p();
        ++tx_errors;
        _mutex.v();
    }

    void rx_ok(unsigned int bytes) {
        _mutex.p();
        ++rx_packets;
        rx_bytes += bytes;
        _mutex.v();
    }

    void rx_fail() {
        _mutex.p();
        ++rx_errors;
        _mutex.v();
    }

    void rx_drop() {
        _mutex.p();
        ++rx_dropped;
        _mutex.v();
    }

 private:
    Semaphore _mutex{1};
};

#endif  // UTILS_STATISTICS_H_
