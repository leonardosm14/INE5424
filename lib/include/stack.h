/**
 * stack.h
 * INE5424
 *
 * The library's entry point, and the only header an application includes. It
 * assembles the stack - Communicator over Protocol over NIC over Engine - and
 * hands out the channel, so no application ever names a layer below its
 * end-point.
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

// NIC and Protocol have protected constructors: specialising them is how the
// library instantiates its own stack without letting anyone else do it. This
// class is ours, so exposing the NIC's own start() here costs the specification
// nothing.
class Network_Interface : public NIC<Engine> {
 public:
    using NIC::start;  // Engine is a private base of NIC, so name it by the class
};

class Channel : public Protocol<Network_Interface> {
 public:
    explicit Channel(Network_Interface *nic) : Protocol<Network_Interface>(nic) {
    }
};

typedef Communicator<Channel> Endpoint;
typedef Channel::Address Address;
typedef Channel::Port Port;

// The queue is a ring, so one slot is spent telling full from empty: what it
// holds is QUEUE_SIZE - 1.
static_assert(Endpoint::QUEUE_SIZE - 1 >= Network_Interface::BUFFER_SIZE,
              "an end-point must be able to queue the whole buffer pool");

// The single stack of this process, built on first use.
Channel *channel();

// This host's address on the given port: the physical half is the interface's,
// which is the library's business and not the application's.
Address local(Port port);

#endif  // STACK_H_
