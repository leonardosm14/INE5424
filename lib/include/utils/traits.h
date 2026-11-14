/**
 * traits.h
 * INE5424
 *
 * Configuration constants, looked up by the type that uses them.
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
class Secret;
class Shared_Engine;

template <typename Engine>
class NIC;

// Every process talks on the local bus; the gateway and the RSUs also open the
// raw socket, as the second NIC.
template <typename Local = NIC<Shared_Engine>, typename External = NIC<Engine>>
class Protocol;

template <typename Engine>
struct Traits<NIC<Engine>> {
    static constexpr unsigned int SEND_BUFFERS = 16;
    static constexpr unsigned int RECEIVE_BUFFERS = 16;
};

template <typename Local, typename External>
struct Traits<Protocol<Local, External>> {
    // IEEE 802 local experimental ethertype.
    static constexpr unsigned short ETHERNET_PROTOCOL_NUMBER = 0x88B5;
    // The VM's drivers and its secret; the unit tests put their own in their place.
    typedef ::Clock Clock;
    typedef ::GPS GPS;
    typedef ::Secret Secret;
};

template <>
struct Traits<Engine> {
    static constexpr const char *INTERFACE = "eth0";
    static constexpr unsigned short PROTOCOL = Traits<Protocol<>>::ETHERNET_PROTOCOL_NUMBER;
};

// Members: the five components, the gateway and two spare.
template <>
struct Traits<Local_Bus> {
    static constexpr key_t KEY = 0x494E4535;
    static constexpr unsigned int MEMBERS = 8;
    static constexpr unsigned int CAPACITY = 1024;
};

template <>
struct Traits<Clock> {
    static constexpr const char *MODULE = "/student/kernell_clock.ko";
};

template <>
struct Traits<GPS> {
    static constexpr const char *MODULE = "/student/kernell_gps.ko";
};

template <>
struct Traits<Message> {
    static constexpr unsigned int MAX_SIZE = 72;
};

#endif  // UTILS_TRAITS_H_
