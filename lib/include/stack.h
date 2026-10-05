/**
 * stack.h
 * INE5424
 *
 * The library's entry point, and the only header an application includes. It
 * assembles the stack, Communicator over Protocol over NIC over Shared_Engine,
 * and hands out the channel, so no application ever names a layer below its own
 * end-point. It also names the gateway, which the vehicle runs to connect its
 * components to the other vehicles.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef STACK_H_
#define STACK_H_

#include "lib/include/communicator.h"
#include "lib/include/engine.h"
#include "lib/include/message.h"
#include "lib/include/nic.h"
#include "lib/include/protocol.h"
#include "lib/include/shared_engine.h"

// NIC and Protocol have protected constructors, so a stack is built by
// specialising them rather than by instantiating them directly. This is the
// library's own specialisation, so re-exposing the NIC's start() costs nothing.
// The unit tests specialise them too, which is how they reach the layers.
class Network_Interface : public NIC<Shared_Engine> {
 public:
    using NIC::start;  // protected in NIC, public here
    using NIC::stop;
};

// The external interface is nothing but the stage-one NIC<Engine> over the raw
// socket. Only the gateway ever builds one.
class External_Interface : public NIC<Engine> {
 public:
    using NIC::start;
    using NIC::stop;
};

// The one Channel every agent uses: a component, or the vehicle itself when it
// talks to the others. It spans the bus alone; reaching the other vehicles is
// the gateway's job, over the same bus.
class Channel : public Protocol<Network_Interface> {
 public:
    explicit Channel(Network_Interface *nic) : Protocol<Network_Interface>(nic) {
    }
};

typedef Communicator<Channel> Endpoint;
typedef Channel::Address Address;
typedef Channel::Port Port;

// The queue is a ring and spends one slot telling full from empty, so it really
// holds QUEUE_SIZE - 1.
static_assert(Endpoint::QUEUE_SIZE - 1 >= Network_Interface::BUFFER_SIZE,
              "an end-point must be able to queue the whole buffer pool");

// The single stack of this process, built on first use.
Channel *channel();

// This host's address on the given port. The physical half comes from the
// interface, which is the library's business and not the application's.
Address local(Port port);

// The vehicle's gateway. It carries no end-points of its own: it is a Protocol
// over its own membership of the bus and the external interface, and it only
// routes between the two. That is why it is a type apart from Channel, with its
// own statics and its own bus slot: sharing the agents' slot would hide from
// them every frame it put back on the bus, since the bus never delivers to the
// sender's own slot. Build it after the components are forked, as fork copies no
// thread and no socket.
class Bridge : public Protocol<Network_Interface, External_Interface> {
 public:
    explicit Bridge(Network_Interface *nic)
            : Protocol<Network_Interface, External_Interface>(nic) {
    }
};

class Gateway {
 public:
    Gateway() : _bridge(&_local) {
        _bridge.bind_external(&_external);
        _local.start();
        _external.start();
    }
    ~Gateway() {
        _external.stop();
        _local.stop();
        _bridge.unbind_external();
    }

    Gateway(const Gateway &) = delete;
    Gateway &operator=(const Gateway &) = delete;

 private:
    Network_Interface _local;
    External_Interface _external;
    Bridge _bridge;
};

#endif  // STACK_H_
