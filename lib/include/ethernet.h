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
#include <type_traits>

class Ethernet {
 public:
    static const unsigned int ADDRESS_SIZE = 6;
    static const unsigned int MTU = 1500;

    typedef std::uint16_t Protocol;

    class Address {
     public:
        Address() : _bytes{} {
        }

        explicit Address(const unsigned char mac[ADDRESS_SIZE]) {
            std::memcpy(_bytes, mac, ADDRESS_SIZE);
        }

        constexpr Address(unsigned char b0, unsigned char b1, unsigned char b2, unsigned char b3,
                          unsigned char b4, unsigned char b5)
                : _bytes{b0, b1, b2, b3, b4, b5} {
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
    };

    // Wire header: destination/source MAC addresses plus the ethertype used to
    // demultiplex frames to the protocol interested in them. The static
    // assertions below are the layout guarantee: a packed attribute would be
    // ignored here anyway, since Address has constructors.
    struct Header {
        Address dst;
        Address src;
        Protocol prot;
    };

    struct Frame {
        Header header;
        unsigned char payload[MTU];
    };
};

inline const Ethernet::Address Ethernet::Address::BROADCAST(0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF);

static_assert(sizeof(Ethernet::Header) == 14, "Ethernet header must match the wire format");
static_assert(sizeof(Ethernet::Frame) == 14 + Ethernet::MTU, "Frame must be header + payload");
static_assert(std::is_standard_layout<Ethernet::Frame>::value,
              "Frame is handed to the kernel as raw bytes");

#endif  // ETHERNET_H_
