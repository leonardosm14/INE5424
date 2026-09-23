/**
 * message.h
 * INE5424
 *
 * What the application hands to a Communicator and gets back from it. A message
 * is M = {origin, payload}: the opaque payload the application fills, plus the
 * origin the library stamps on reception so the message can be answered.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef MESSAGE_H_
#define MESSAGE_H_

#include <cstring>

#include "lib/include/ethernet.h"
#include "lib/include/utils/traits.h"

class Message {
 public:
    // Physical address plus port: unique network-wide, so a receiver can reply
    // to the exact sender without the payload having to carry it.
    struct Origin {
        Ethernet::Address paddr;
        unsigned short port;
    };

    static const unsigned int MAX_SIZE = Traits<Message>::MAX_SIZE;

    Message() : _origin{}, _size(0), _data{} {
    }

    Message(const void *data, unsigned int size) : _origin{}, _size(0), _data{} {
        this->data(data, size);
    }

    const Origin &origin() const {
        return _origin;
    }

    void origin(Ethernet::Address paddr, unsigned short port) {
        _origin.paddr = paddr;
        _origin.port = port;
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
    Origin _origin;
    unsigned int _size;
    unsigned char _data[MAX_SIZE];
};

#endif  // MESSAGE_H_
