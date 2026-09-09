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

    // The receive thread starts once the whole stack exists and stops before
    // any part of it ceases to. Without this, ~Channel runs while the thread is
    // still draining, and a notification reaches a Protocol whose vptr the
    // derived destructor has already rewritten.
    ~Stack() {
        nic.stop();
    }
};

Stack &stack() {
    static Stack stack;
    // Only here, with the whole stack up. Started any earlier, the receive
    // thread could notify a Protocol whose constructor had not finished.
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
