/**
 * stack.h
 * INE5424
 *
 * The header an application includes. Each process has one stack,
 * Protocol<> over NIC<Shared_Engine>; the gateway, the RSUs and the central
 * RSU also get the raw socket, NIC<Engine>. An application calls init() once,
 * talks through Agents and calls finish() at the end.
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

typedef Smart_Data<Protocol<>> Agent;
typedef Protocol<>::Port Port;
typedef Protocol<>::Address Address;
typedef Protocol<>::Station Station;

// Builds this process's stack and brings it up: time, then space. Returns once
// the machine's clock is synchronised and the GPS has placed it.
void init(Station station);

// Takes the stack down, once every end-point is gone: the process leaves the
// bus and the PTP reports how it went.
void finish();

// The stack init() built.
Protocol<> *protocol();

// This machine's address on a port.
Address local(Port port);

#endif  // STACK_H_
