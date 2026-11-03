/**
 * message.h
 * INE5424
 *
 * M = {origin, timestamp, payload}. The application fills the payload and,
 * to address someone, the destination; the library fills origin and
 * timestamp, and on arrival the destination it was sent to.
 */

#ifndef MESSAGE_H_
#define MESSAGE_H_

#include <cstdint>
#include <cstring>

#include "lib/include/ethernet.h"
#include "lib/include/position.h"
#include "lib/include/utils/traits.h"

class Message {
 public:
    struct Destination {
        Ethernet::Address paddr;
        std::uint32_t port;
    };
    struct Origin : Destination {
        Position position;
    };

    static const unsigned int MAX_SIZE = Traits<Message>::MAX_SIZE;

    Message() : _origin{}, _destination{}, _timestamp(0), _size(0), _data{} {
    }
    Message(const void *data, unsigned int size) : Message() {
        this->data(data, size);
    }

    // Left null, the message goes to everyone.
    const Destination &destination() const {
        return _destination;
    }
    void destination(Ethernet::Address paddr, std::uint32_t port) {
        _destination = Destination{paddr, port};
    }

    const Origin &origin() const {
        return _origin;
    }
    void origin(Ethernet::Address paddr, std::uint32_t port, Position position = Position()) {
        _origin.paddr = paddr;
        _origin.port = port;
        _origin.position = position;
    }

    // Synchronised time at the origin, in ns.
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
        this->size(size);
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
