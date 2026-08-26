/**
 * buffer.h
 * INE5424
 *
 * One network frame plus how many bytes of it are in use, passed up the stack
 * (NIC to Protocol to Communicator) without being copied. Each buffer carries
 * its own pool state, which saves the NIC a parallel array of flags.
 *
 * That state counts holders rather than being a busy flag, because a logical
 * broadcast hands the same buffer to several end-points at once. The slot only
 * goes back to the pool when the last of them releases it.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef BUFFER_H_
#define BUFFER_H_

#include <atomic>

template <typename T>
class Buffer {
 public:
    Buffer() : _size(0), _holders(0) {
    }

    T *frame() {
        return &_frame;
    }

    unsigned int size() const {
        return _size;
    }

    void size(unsigned int size) {
        _size = size;
    }

    // A free slot has no holders. This and take() run under the NIC's pool
    // mutex, so two allocations cannot claim the same slot.
    bool busy() const {
        return _holders.load(std::memory_order_acquire) != 0;
    }

    // Called from that same scan, with the slot already known to be free.
    void take() {
        _holders.store(1, std::memory_order_release);
    }

    // Extra takers of one notification, added before any of them is woken. An
    // observer woken early would otherwise read, release, and hand the slot back
    // to the pool while the rest had not been told about it yet.
    //
    // Relaxed is enough: this runs under the observed's mutex, and the semaphore
    // post that wakes each taker is what publishes the count to it.
    void hold(unsigned int extra) {
        _holders.fetch_add(extra, std::memory_order_relaxed);
    }

    // How many holders are left, so the caller can tell whether it was the last.
    // acq_rel because the one that hits zero has to see every write the other
    // holders made before the slot goes back to the pool.
    unsigned int release() {
        return _holders.fetch_sub(1, std::memory_order_acq_rel) - 1;
    }

 private:
    T _frame;
    unsigned int _size;
    std::atomic<unsigned int> _holders;
};

#endif  // BUFFER_H_
