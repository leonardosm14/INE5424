/**
 * stack.h
 * INE5424
 *
 * The header an application includes. Each process has one stack,
 * Communicator over Protocol<> over NIC<Shared_Engine>; the Protocol adds the
 * raw socket, NIC<Engine>, for the gateway's and the RSUs' end-points.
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

static_assert(Communicator<Protocol<>>::QUEUE_SIZE - 1 >=
                      NIC<Shared_Engine>::BUFFER_SIZE + NIC<Engine>::BUFFER_SIZE,
              "an end-point must be able to queue both buffer pools");

// This process's stack, built on first use.
Protocol<> *protocol();

// This machine's address on a port.
Protocol<>::Address local(Protocol<>::Port port);

#endif  // STACK_H_
