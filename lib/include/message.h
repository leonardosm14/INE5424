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

    Message() : _origin{}, _timestamp(0), _size(0), _data{} {
    }

    Message(const void *data, unsigned int size) : _origin{}, _timestamp(0), _size(0), _data{} {
        this->data(data, size);
    }

    const Origin &origin() const {
        return _origin;
    }

    void origin(Ethernet::Address paddr, unsigned short port) {
        _origin.paddr = paddr;
        _origin.port = port;
    }

    // The synchronised time the message was stamped with at its origin, in
    // nanoseconds. The library fills it on reception; an application reads it to
    // know when a reading was taken, network-wide. M = {origin, timestamp, payload}.
    long long timestamp() const {
        return _timestamp;
    }
    void timestamp(long long timestamp) {
        _timestamp = timestamp;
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

    // A total order every receiver agrees on, so no two agents disagree about
    // which of two messages came first. Timestamp decides it; the origin breaks
    // a tie, which the synchronisation makes rare but never impossible across
    // the imprecision of virtual machines.
    bool operator<(const Message &other) const {
        if (_timestamp != other._timestamp) {
            return _timestamp < other._timestamp;
        }
        int paddr = std::memcmp(&_origin.paddr, &other._origin.paddr, sizeof(_origin.paddr));
        if (paddr != 0) {
            return paddr < 0;
        }
        return _origin.port < other._origin.port;
    }

 private:
    Origin _origin;
    long long _timestamp;
    unsigned int _size;
    unsigned char _data[MAX_SIZE];
};

#endif  // MESSAGE_H_
