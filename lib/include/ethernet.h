/**
 * ethernet.h
 * INE5424
 *
 * Ethernet frame formats and addressing, shared by NIC and the protocol stack.
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef ETHERNET_H_
#define ETHERNET_H_

#include <cstdint>
#include <cstring>

class Ethernet {
 public:
    static const unsigned int ADDRESS_SIZE = 6;
    static const unsigned int MTU = 1500;

    typedef std::uint16_t Protocol;

    class Address {
     public:
        Address() {
            std::memset(_bytes, 0, ADDRESS_SIZE);
        }
    
        explicit Address(const unsigned char mac[ADDRESS_SIZE]) {
            std::memcpy(_bytes, mac, ADDRESS_SIZE);
        }

        unsigned char *bytes() {
            return _bytes;
        }

        const unsigned char *bytes() const {
            return _bytes;
        }

        bool operator==(const Address &a) const {
            return std::memcmp(_bytes, a._bytes, ADDRESS_SIZE) == 0;
        }
        bool operator!=(const Address &a) const {
            return !(*this == a);
        }

        static const Address BROADCAST;

     private:
        unsigned char _bytes[ADDRESS_SIZE];
    } __attribute__((packed));

    // Wire header: destination/source MAC addresses plus the ethertype used to
    // demultiplex frames to the protocol interested in them.
    struct Header {
        Address dst;
        Address src;
        Protocol prot;
    } __attribute__((packed));

    struct Frame : public Header {
        unsigned char payload[MTU];
    } __attribute__((packed));
};

namespace {
const unsigned char BROADCAST_BYTES[Ethernet::ADDRESS_SIZE] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
};
}  // namespace

inline const Ethernet::Address Ethernet::Address::BROADCAST(BROADCAST_BYTES);

#endif  // ETHERNET_H_
