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

#include <sys/types.h>

template <typename T>
struct Traits;

class Clock;
class Engine;
class GPS;
class Local_Bus;
class Message;

template <typename Engine>
class NIC;

template <typename NIC, typename External = NIC>
class Protocol;

// Two halves rather than one pool, so a burst of arrivals cannot leave the
// sending side with nothing. The size bounds how many frames can sit between
// the drain and the reader; stack.h asserts an end-point queue holds the lot.
template <typename Engine>
struct Traits<NIC<Engine>> {
    static constexpr unsigned int SEND_BUFFERS = 16;
    static constexpr unsigned int RECEIVE_BUFFERS = 16;
};

// The ethertype is the project's, the same whichever media the protocol spans,
// so the specialisation covers every pairing of local and external NIC.
template <typename NIC, typename External>
struct Traits<Protocol<NIC, External>> {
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
};

// The shared-memory bus between the processes of one VM. The key is how they
// all find the same one. Members is how many may join it: the five components
// and the vehicle's gateway, with room for two more. The capacity is how many
// frames a mailbox holds: a thousand frames of 1.5 kB per member, 12 MB in all,
// which a reader keeping up never fills and a burst from the whole fleet cannot
// either.
template <>
struct Traits<Local_Bus> {
    static constexpr key_t KEY = 0x494E4535;
    static constexpr unsigned int MEMBERS = 8;
    static constexpr unsigned int CAPACITY = 1024;
};

// Where the image carries the clock driver, so the first process that needs
// the time can load it.
template <>
struct Traits<Clock> {
    static constexpr const char *MODULE = "/student/kernell_clock.ko";
};

template <>
struct Traits<GPS> {
    static constexpr const char *MODULE = "/student/kernell_gps.ko";
};

// The payload the application sends today is 12 bytes. 72 leaves room for the
// coordinates and codes the next stages add, and stays far below the MTU,
// which is what keeps messages from ever being fragmented.
template <>
struct Traits<Message> {
    static constexpr unsigned int MAX_SIZE = 72;
};

#endif  // UTILS_TRAITS_H_
