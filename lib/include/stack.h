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
#include "lib/include/gateway.h"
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

class Channel : public Protocol<Network_Interface> {
 public:
    explicit Channel(Network_Interface *nic) : Protocol<Network_Interface>(nic) {
    }
};

typedef Communicator<Channel> Endpoint;
typedef Gateway<Engine> Vehicle_Gateway;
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

#endif  // STACK_H_
