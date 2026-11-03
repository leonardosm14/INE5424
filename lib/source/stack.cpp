/**
 * stack.cpp
 * INE5424
 */

#include "lib/include/stack.h"

namespace {

// NIC and Protocol have protected constructors, as the specification has them.
class Bus : public NIC<Shared_Engine> {
 public:
    using NIC::stop;
};

class Stack_Protocol : public Protocol<> {
 public:
    explicit Stack_Protocol(NIC<Shared_Engine> *nic) : Protocol(nic) {
    }
};

struct Stack {
    Bus nic;
    Stack_Protocol protocol{&nic};

    // The receive thread stops before the Protocol it notifies is destroyed.
    ~Stack() {
        nic.stop();
    }
};

Stack *stack = nullptr;

}  // namespace

void init(Station station) {
    stack = new Stack;
    Protocol<>::init(station);
}

void finish() {
    delete stack;
}

Protocol<> *protocol() {
    return &stack->protocol;
}

Address local(Port port) {
    return Address(stack->nic.address(), port);
}
