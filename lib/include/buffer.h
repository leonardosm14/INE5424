/**
 * buffer.h
 * INE5424
 *
 * A frame and its length, passed up the stack without copies. It counts its
 * holders because a broadcast hands one buffer to several end-points; the last
 * to release it gives it back to the pool.
 */

#ifndef BUFFER_H_
#define BUFFER_H_

#include "lib/include/utils/semaphore.h"

template <typename T>
class Buffer {
 public:
    T *frame() {
        return &_frame;
    }

    unsigned int size() const {
        return _size;
    }
    void size(unsigned int size) {
        _size = size;
    }

    // Takes the buffer if nobody holds it.
    bool take() {
        _mutex.p();
        bool free = _holders == 0;
        if (free) {
            _holders = 1;
        }
        _mutex.v();
        return free;
    }

    void hold(unsigned int extra) {
        _mutex.p();
        _holders += extra;
        _mutex.v();
    }

    // How many holders are left.
    unsigned int release() {
        _mutex.p();
        unsigned int left = --_holders;
        _mutex.v();
        return left;
    }

 private:
    T _frame;
    unsigned int _size = 0;
    unsigned int _holders = 0;
    Semaphore _mutex{1};
};

#endif  // BUFFER_H_
