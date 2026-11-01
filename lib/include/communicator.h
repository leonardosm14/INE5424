/**
 * communicator.h
 * INE5424
 *
 * The end-point the application sees. It observes the protocol on its own port
 * and sleeps on a semaphore until something arrives for it, so receiving never
 * has to be arranged with the sender beforehand. With Message, Port and the
 * channel() and local() of stack.h, it is the whole surface an application
 * touches.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef COMMUNICATOR_H_
#define COMMUNICATOR_H_

#include "lib/include/message.h"
#include "lib/include/observer.h"

template <typename Channel>
class Communicator final
        : public Concurrent_Observer<typename Channel::Observer::Observed_Data,
                                     typename Channel::Observer::Observing_Condition> {
    typedef Concurrent_Observer<typename Channel::Observer::Observed_Data,
                                typename Channel::Observer::Observing_Condition>
            Observer;

 public:
    typedef typename Channel::Buffer Buffer;
    typedef typename Channel::Address Address;

    Communicator(Channel *channel, Address address) : _channel(channel), _address(address) {
        _channel->attach(this, address);
    }

    ~Communicator() {
        Channel::detach(this, _address);
    }

    // The destination travels in the message, as the logical address the
    // Protocol decides the medium from. A message that names none goes to
    // everyone; the link layer is broadcast either way.
    bool send(const Message *message) {
        Address to(message->destination().paddr, message->destination().port);
        if (!to) {
            to = Channel::Address::BROADCAST;
        }
        return (_channel->send(_address, to, message->data(), message->size()) > 0);
    }

    // The machine's synchronised time, the clock every message is stamped with,
    // so a receiver can tell how long ago a message was produced: now() minus
    // Message::timestamp(), the same for a message from a sibling and from
    // another vehicle.
    long long now() const {
        return Channel::now();
    }

    // Where this machine is, the position every message it sends is stamped
    // with, and the quadrant of which is the one a message must have been sent
    // from to get here.
    Position position() const {
        return Channel::position();
    }

    // Detaches first so nothing more is delivered here, then posts the semaphore
    // once. What was already queued still comes out of receive() normally, and
    // the extra post is what makes the call after the last of them return false
    // instead of blocking. No buffer stays stuck in an end-point that stopped
    // reading. There is no way back: an end-point that reads past that false
    // would block for good.
    void stop() {
        _channel->detach(this, _address);
        Observer::stop();
    }

    bool receive(Message *message) {
        Buffer *buf = Observer::updated();  // block until a notification is triggered
        if (buf == nullptr) {
            return false;  // released by Concurrent_Observer::stop()
        }
        // The sender, the origin timestamp and the position come from the
        // headers the frame already carries, and go into the message so it can
        // be answered and placed in time and space:
        // M = {origin, timestamp, payload}.
        Address from;
        long long timestamp = 0;
        Position position;
        int size = _channel->receive(buf, &from, &timestamp, &position, message->data(),
                                     Message::MAX_SIZE);
        message->origin(from.paddr(), from.port(), position);
        message->timestamp(timestamp);
        message->size(size);
        return true;
    }

 private:
    // The specification writes this, and it is where a notification lands: the
    // protocol's observed calls it and it forwards to the queueing update in
    // Concurrent_Observer. `override` makes the compiler check the two match.
    void update(typename Channel::Observed *, typename Channel::Observer::Observing_Condition c,
                Buffer *buf) override {
        Observer::update(c, buf);  // releases the thread waiting for data
    }

    Channel *_channel;
    Address _address;
};

#endif  // COMMUNICATOR_H_
