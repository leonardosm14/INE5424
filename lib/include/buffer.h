/**
 * buffer.h
 * INE5424
 *
 * Owns a single network frame plus the number of bytes actually in use, so it
 * can be passed around the stack (NIC -> Protocol -> Communicator) without
 * copies. The pool slot state lives here too, so a buffer carries its own
 * allocation status instead of the NIC keeping a parallel array.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef BUFFER_H_
#define BUFFER_H_

template <typename T>
class Buffer {
 public:
    Buffer() : _size(0), _busy(false) {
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

    bool busy() const {
        return _busy;
    }

    void busy(bool busy) {
        _busy = busy;
    }

 private:
    T _frame;
    unsigned int _size;
    bool _busy;
};

#endif  // BUFFER_H_
