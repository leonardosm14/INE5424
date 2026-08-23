/**
 * so2.cpp
 * INE5424
 *
 * Copyright (c) 2026. All rights reserved.
 */

#include "lib/include/so2.h"

namespace {

struct Stack {
    Network_Interface nic;
    Channel channel{&nic};
};

Stack &stack() {
    static Stack stack;
    return stack;
}

}  // namespace

Channel *channel() {
    return &stack().channel;
}

Address local(Port port) {
    return Address(stack().nic.address(), port);
}
