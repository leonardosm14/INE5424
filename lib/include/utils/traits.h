/**
 * traits.h
 * INE5424
 *
 * Per-class configuration constants, looked up by type so each class reads its
 * own settings (the NIC its pool sizes, the Protocol its ethertype).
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

// Two halves rather than one pool, so a burst of arrivals cannot leave the
// sending side with nothing. The size bounds how many frames can sit between
// the drain and the reader; stack.h asserts an end-point queue holds the lot.
template <typename Engine>
struct Traits<NIC<Engine>> {
    static constexpr unsigned int SEND_BUFFERS = 16;
    static constexpr unsigned int RECEIVE_BUFFERS = 16;
};

template <typename NIC>
struct Traits<Protocol<NIC>> {
    // IANA's IEEE 802 registry reserves 88B5 and 88B6 as local experimental
    // ethertypes, for in-house protocols like this one. The unit tests use the
    // other one as the number nobody registered for.
    static constexpr unsigned short ETHERNET_PROTOCOL_NUMBER = 0x88B5;
};

template <>
struct Traits<Engine> {
    static constexpr const char *INTERFACE = "eth0";
    // The socket binds to this, so the kernel drops every other ethertype
    // before the process is woken.
    static constexpr unsigned short PROTOCOL =
            Traits<Protocol<NIC<Engine>>>::ETHERNET_PROTOCOL_NUMBER;

    // The shared-memory bus that carries frames between processes of one VM: its
    // System V key, how many processes it holds, and how many frames each may
    // queue.
    static constexpr int LOCAL_KEY = 0x494E4535;
    static constexpr unsigned int LOCAL_PARTICIPANTS = 32;
    static constexpr unsigned int LOCAL_CAPACITY = 64;
};

// The payload the application sends today is 13 bytes. 64 leaves room for the
// timestamp and coordinates the next stages add, and stays far below the MTU,
// which is what keeps messages from ever being fragmented.
template <>
struct Traits<Message> {
    static constexpr unsigned int MAX_SIZE = 64;
};

#endif  // UTILS_TRAITS_H_
