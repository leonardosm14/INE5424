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

#include "lib/include/utils/semaphore.h"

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

    // busy()/take() are called from the NIC's pool scan, hold() from the
    // observed's notification and release() from whichever thread frees a
    // buffer; none of those share a lock, so _holders keeps its own.
    bool busy() const {
        _mutex.p();
        bool result = _holders != 0;
        _mutex.v();
        return result;
    }

    // Called from that same scan, with the slot already known to be free.
    void take() {
        _mutex.p();
        _holders = 1;
        _mutex.v();
    }

    // Extra takers of one notification, added before any of them is woken. An
    // observer woken early would otherwise read, release, and hand the slot back
    // to the pool while the rest had not been told about it yet.
    void hold(unsigned int extra) {
        _mutex.p();
        _holders += extra;
        _mutex.v();
    }

    // How many holders are left, so the caller can tell whether it was the last.
    unsigned int release() {
        _mutex.p();
        unsigned int left = --_holders;
        _mutex.v();
        return left;
    }

 private:
    T _frame;
    unsigned int _size;
    unsigned int _holders;
    mutable Semaphore _mutex{1};
};

#endif  // BUFFER_H_
