/**
 * communicator.h
 * INE5424
 *
 * The end-point an application holds. It observes its port on the Protocol
 * and receive() sleeps until something arrives.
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

    // Returns only once the machine's clock is synchronised.
    Communicator(Channel *channel, Address address) : _channel(channel), _address(address) {
        _channel->attach(this, address);
    }

    ~Communicator() {
        Channel::detach(this, _address);
    }

    // To the message's destination, or to everyone when it names none.
    bool send(const Message *message) {
        Address to(message->destination().paddr, message->destination().port);
        if (!to) {
            to = Channel::Address::BROADCAST;
        }
        return _channel->send(_address, to, message->data(), message->size()) > 0;
    }

    // False once stop() was called and what had arrived was read.
    bool receive(Message *message) {
        Buffer *buf = Observer::updated();
        if (buf == nullptr) {
            return false;
        }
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

    void stop() {
        _channel->detach(this, _address);
        Observer::stop();
    }

    long long now() const {
        return Channel::now();
    }

    Position position() const {
        return Channel::position();
    }

 private:
    void update(typename Channel::Observed *, typename Channel::Observer::Observing_Condition c,
                Buffer *buf) override {
        Observer::update(c, buf);
    }

    Channel *_channel;
    Address _address;
};

#endif  // COMMUNICATOR_H_
