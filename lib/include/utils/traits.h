/**
 * traits.h
 * INE5424
 *
 * Per-class configuration constants, referenced by name so each class can
 * pick up its own settings (e.g. NIC's buffer pool size)
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef UTILS_TRAITS_H_
#define UTILS_TRAITS_H_

template <typename T>
struct Traits;

class Engine;
class Message;

template <typename Engine>
class NIC;

template <typename NIC>
class Protocol;

template <typename Engine>
struct Traits<NIC<Engine>> {
    static const unsigned int SEND_BUFFERS = 16;
    static const unsigned int RECEIVE_BUFFERS = 16;
};

template <typename NIC>
struct Traits<Protocol<NIC>> {
    // IANA's IEEE 802 Numbers registry reserves 88B5 as "IEEE Std 802 - Local
    // Experimental Ethertype", which is what an in-house protocol is meant to use.
    static const unsigned short ETHERNET_PROTOCOL_NUMBER = 0x88B5;
};

template <>
struct Traits<Engine> {
    static constexpr const char *INTERFACE = "eth0";
    // The socket is bound to the ethertype of the protocol running above it, so
    // the kernel drops everything else before waking this process up.
    static const unsigned short PROTOCOL =
            Traits<Protocol<NIC<Engine>>>::ETHERNET_PROTOCOL_NUMBER;
};

template <>
struct Traits<Message> {
    static const unsigned int MAX_SIZE = 64;
};

#endif  // UTILS_TRAITS_H_
