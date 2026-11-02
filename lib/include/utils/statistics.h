/**
 * statistics.h
 * INE5424
 *
 * NIC counters; the sending thread and the receive thread both update them.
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
    unsigned int rx_dropped = 0;  // no protocol registered for the ethertype
    unsigned int rx_errors = 0;

    void sent(int bytes) {
        _mutex.p();
        if (bytes > 0) {
            ++tx_packets;
            tx_bytes += bytes;
        } else {
            ++tx_errors;
        }
        _mutex.v();
    }

    void received(int bytes) {
        _mutex.p();
        if (bytes > 0) {
            ++rx_packets;
            rx_bytes += bytes;
        } else {
            ++rx_errors;
        }
        _mutex.v();
    }

    void dropped() {
        _mutex.p();
        ++rx_dropped;
        _mutex.v();
    }

 private:
    Semaphore _mutex{1};
};

#endif  // UTILS_STATISTICS_H_
