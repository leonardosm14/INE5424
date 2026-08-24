/**
 * communicator.h
 * INE5424
 *
 * The communication end-point the application sees, and the only class of this
 * library it needs. It observes the protocol on its own port and sleeps on a
 * semaphore until a message for it arrives, so reception never needs a
 * rendezvous with the sender.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef COMMUNICATOR_H_
#define COMMUNICATOR_H_

#include "lib/include/message.h"
#include "lib/include/observer.h"

template <typename Channel>
class Communicator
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

    // Every message goes to the link-layer broadcast address: who should act on
    // it is decided above, never by the network.
    bool send(const Message *message) {
        return (_channel->send(_address, Channel::Address::BROADCAST, message->data(),
                               message->size()) > 0);
    }

    // Leaves the protocol first, so nothing else is delivered here, and only
    // then releases the reader: what is already queued is still drained by it,
    // and no buffer is left held by an end-point that stopped reading. It is a
    // one-way door: a receive() after it would wait for a release that is not
    // coming again.
    void stop() {
        _channel->detach(this, _address);
        Observer::stop();
    }

    bool receive(Message *message) {
        for (;;) {
            Buffer *buf = Observer::updated();  // block until a notification is triggered
            if (buf == nullptr) {
                return false;  // released by Concurrent_Observer::stop()
            }
            // The protocol reports who sent it, and this end-point drops it: an
            // end-point uses no explicit addressing, so identifying the origin is
            // the message's own business.
            Address from;
            int size = _channel->receive(buf, &from, message->data(), Message::MAX_SIZE);
            if (size < 0) {
                continue;  // a packet this end-point cannot read is not an end of stream
            }
            message->size(size);
            return true;
        }
    }

 private:
    // Written by the specification, and this is the notification entry point:
    // the protocol's observed calls it, and it forwards to the queueing update
    // the specification writes in Concurrent_Observer. `override` is what makes
    // the compiler prove the two still line up.
    void update(typename Channel::Observed *, typename Channel::Observer::Observing_Condition c,
                Buffer *buf) override {
        Observer::update(c, buf);  // releases the thread waiting for data
    }

    Channel *_channel;
    Address _address;
};

#endif  // COMMUNICATOR_H_
