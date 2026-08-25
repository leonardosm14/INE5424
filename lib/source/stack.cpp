/**
 * stack.cpp
 * INE5424
 *
 * Copyright (c) 2026. All rights reserved.
 */

#include "lib/include/stack.h"

namespace {

struct Stack {
    Network_Interface nic;
    Channel channel{&nic};
};

Stack &stack() {
    static Stack stack;
    // Only here, with the whole stack built. Inside the constructor of Channel
    // the receive thread would already be able to notify a Protocol whose
    // most-derived constructor had not finished.
    stack.nic.start();
    return stack;
}

}  // namespace

Channel *channel() {
    return &stack().channel;
}

Address local(Port port) {
    return Address(stack().nic.address(), port);
}
