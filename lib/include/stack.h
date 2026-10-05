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
#include "lib/include/ptp.h"
#include "lib/include/shared_engine.h"

#include <memory>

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

// The one Channel every process builds, over its bus NIC. It is the same type in a
// component and in the gateway: the gateway just binds the external interface to
// it (Protocol::bind_external), which is what makes a process the gateway.
class Channel : public Protocol<Network_Interface, External_Interface> {
 public:
    explicit Channel(Network_Interface *nic)
            : Protocol<Network_Interface, External_Interface>(nic) {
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

// The vehicle's gateway: the process holding the raw socket. It keeps no
// end-points, so it never calls channel(); it owns its own Channel over its own
// bus NIC and binds the external interface to it. Build it after the components
// are forked, as fork copies no thread and no socket.
// The vehicle that starts as the PTP master. If it goes away, the slave with
// the lowest MAC takes over (see ptp.h).
static const unsigned int PTP_MASTER_ID = 1;

class Gateway {
 public:
    explicit Gateway(unsigned int vehicle_id) : _channel(&_local) {
        _channel.bind_external(&_external);
        _local.start();
        _external.start();

        // The offset lives on the bus, so every process of the vehicle reads it.
        Network_Interface *local = &_local;
        _ptp.reset(new PTP(vehicle_id == PTP_MASTER_ID, _external.address(), &Channel::send_ptp,
                           [local] { return local->clock_offset(); },
                           [local](long long delta) { local->adjust_clock(delta); }));
        Channel::attach_ptp(_ptp.get());
        _ptp->start();
    }
    ~Gateway() {
        _ptp->stop();
        Channel::detach_ptp();
        _external.stop();
        _local.stop();
        _channel.unbind_external();
    }

    Gateway(const Gateway &) = delete;
    Gateway &operator=(const Gateway &) = delete;

 private:
    Network_Interface _local;
    External_Interface _external;
    Channel _channel;
    std::unique_ptr<PTP> _ptp;
};

#endif  // STACK_H_
