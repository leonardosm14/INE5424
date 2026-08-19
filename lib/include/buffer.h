/**
 * buffer.h
 * INE5424
 *
 * Owns a single network frame plus the number of bytes actually in use, so it
 * can be passed around the stack (NIC -> Observer -> Protocol) without copies.
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef BUFFER_H_
#define BUFFER_H_

template <typename T>
class Buffer {
 public:
    Buffer() : _size(0) {
    }

    T *frame() {
        return &_frame;
    }
    const T *frame() const {
        return &_frame;
    }

    unsigned int size() const {
        return _size;
    }

    void size(unsigned int size) {
        _size = size;
    }

 private:
    T _frame;
    unsigned int _size;
};

#endif  // BUFFER_H_
