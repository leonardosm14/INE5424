/**
 * message.h
 * INE5424
 *
 * What the application hands to a Communicator and gets back from it. A message
 * is M = {origin, timestamp, payload}: the opaque payload the application fills,
 * plus the origin, which includes the position the sender was at, and the
 * timestamp, which the library fills on reception, so the
 * message can be answered and placed in time. Where it goes is the message's
 * too: the Communicator takes the destination from here.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef MESSAGE_H_
#define MESSAGE_H_

#include <cstring>

#include "lib/include/ethernet.h"
#include "lib/include/position.h"
#include "lib/include/utils/traits.h"

class Message {
 public:
    // Physical address plus port: unique network-wide, so a receiver can reply
    // to the exact sender without the payload having to carry it. The same pair
    // names where a message goes.
    struct Destination {
        Ethernet::Address paddr;
        unsigned short port;
    };
    // Where the sender was when it sent, filled on reception like the rest of
    // the origin.
    struct Origin : Destination {
        Position position;
    };

    static const unsigned int MAX_SIZE = Traits<Message>::MAX_SIZE;

    Message() : _origin{}, _destination{}, _timestamp(0), _size(0), _data{} {
    }

    Message(const void *data, unsigned int size)
            : _origin{}, _destination{}, _timestamp(0), _size(0), _data{} {
        this->data(data, size);
    }

    // Left unset, it is the null address, and the Communicator sends to
    // everyone. Set to the origin of a message, it answers that sender.
    const Destination &destination() const {
        return _destination;
    }

    void destination(Ethernet::Address paddr, unsigned short port) {
        _destination.paddr = paddr;
        _destination.port = port;
    }

    const Origin &origin() const {
        return _origin;
    }

    void origin(Ethernet::Address paddr, unsigned short port,
                Position position = Position()) {
        _origin.paddr = paddr;
        _origin.port = port;
        _origin.position = position;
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

 private:
    Origin _origin;
    Destination _destination;
    long long _timestamp;
    unsigned int _size;
    unsigned char _data[MAX_SIZE];
};

#endif  // MESSAGE_H_
