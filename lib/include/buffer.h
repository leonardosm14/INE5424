/**
 * buffer.h
 * INE5424
 *
 * Owns a single network frame plus the number of bytes actually in use, so it
 * can be passed around the stack (NIC -> Protocol -> Communicator) without
 * copies. The pool slot state lives here too, so a buffer carries its own
 * allocation status instead of the NIC keeping a parallel array.
 *
 * That status is a count of holders, not a flag, because a logical broadcast
 * hands the same buffer to every end-point registered on the condition. The
 * pool takes one reference when it hands the buffer out, a fan-out adds one per
 * extra taker, and the slot returns to the pool when the last holder releases
 * it: whoever reads last frees it, and nobody reads a slot that was already
 * handed out again.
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

    // A free slot has no holders. Read by the pool scan, which runs under the
    // NIC's pool mutex, so no two allocations can claim the same slot.
    bool busy() const {
        return _holders.load(std::memory_order_acquire) != 0;
    }

    // The pool hands the slot out. Called only from that scan, so the slot is
    // known to be free and the store cannot race another allocation.
    void take() {
        _holders.store(1, std::memory_order_release);
    }

    // Extra takers of one notification. Called before any of them is woken:
    // an observer released early could otherwise return the slot to the pool
    // while the ones after it have not been told yet.
    void hold(unsigned int extra) {
        _holders.fetch_add(extra, std::memory_order_relaxed);
    }

    // Returns how many holders are left, so the caller knows whether it was the
    // last one and the slot is now free.
    unsigned int release() {
        return _holders.fetch_sub(1, std::memory_order_acq_rel) - 1;
    }

 private:
    T _frame;
    unsigned int _size;
    std::atomic<unsigned int> _holders;
};

#endif  // BUFFER_H_
