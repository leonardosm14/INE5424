/**
 * stack.h
 * INE5424
 *
 * The library's entry point, and the only header an application includes. It
 * assembles the stack, Communicator over Protocol over NIC over Shared_Engine,
 * with a second NIC over the raw socket that the Protocol brings up itself for
 * the gateway's and the RSU's addresses, and hands out the channel, so no
 * application ever names a layer below its own end-point.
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
#include "lib/include/smart_data.h"
#include "lib/include/teds.h"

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
// socket. The Protocol builds it for the gateway's and the RSU's end-points.
class External_Interface : public NIC<Engine> {
 public:
    using NIC::start;
    using NIC::stop;
};

// The one Channel every process builds, the same type everywhere.
class Channel : public Protocol<Network_Interface, External_Interface> {
 public:
    explicit Channel(Network_Interface *nic)
            : Protocol<Network_Interface, External_Interface>(nic) {
    }
};

typedef Communicator<Channel> Endpoint;
typedef Smart_Data<Channel> Smart;
typedef Channel::Address Address;
typedef Channel::Port Port;

// The ports whose meaning the library fixes. Any other is the application's.
const Port PORT_ANY = Channel::PORT_ANY;
const Port PORT_RCU = Channel::PORT_RCU;
const Port PORT_RSU = Channel::PORT_RSU;
const Port PORT_CENTRAL = Channel::PORT_CENTRAL;

// The queue is a ring and spends one slot telling full from empty, so it really
// holds QUEUE_SIZE - 1. The gateway's end-point is handed buffers from both
// pools.
static_assert(Endpoint::QUEUE_SIZE - 1 >=
                      Network_Interface::BUFFER_SIZE + External_Interface::BUFFER_SIZE,
              "an end-point must be able to queue both buffer pools");

// The single stack of this process, built on first use.
Channel *channel();

// This host's address on the given port. The physical half comes from the
// interface, which is the library's business and not the application's.
Address local(Port port);

#endif  // STACK_H_
