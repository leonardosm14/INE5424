/**
 * message.h
 * INE5424
 *
 * What the application hands to and takes from a Communicator. In this stage a
 * message is M = {.*}: an opaque byte array. The library never looks inside it;
 * giving those bytes meaning is the application's business.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef MESSAGE_H_
#define MESSAGE_H_

#include <cstring>

#include "lib/include/utils/traits.h"

class Message {
 public:
    static const unsigned int MAX_SIZE = Traits<Message>::MAX_SIZE;

    Message() : _size(0), _data{} {
    }

    Message(const void *data, unsigned int size) : _size(0), _data{} {
        this->data(data, size);
    }

    void *data() {
        return _data;
    }
    const void *data() const {
        return _data;
    }

    void data(const void *data, unsigned int size) {
        _size = size > MAX_SIZE ? MAX_SIZE : size;
        std::memcpy(_data, data, _size);
    }

    unsigned int size() const {
        return _size;
    }
    void size(unsigned int size) {
        _size = size > MAX_SIZE ? MAX_SIZE : size;
    }

 private:
    unsigned int _size;
    unsigned char _data[MAX_SIZE];
};

#endif  // MESSAGE_H_
