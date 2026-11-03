/**
 * communicator.h
 * INE5424
 *
 * The end-point an application holds. It observes its port on the Protocol,
 * and any other it listens on, and receive() sleeps until something arrives.
 */

#ifndef COMMUNICATOR_H_
#define COMMUNICATOR_H_

#include <vector>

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
    typedef typename Channel::Port Port;

    Communicator(Channel *channel, Address address) : _channel(channel), _address(address) {
        listen(address.port());
    }

    ~Communicator() {
        stop();
    }

    // Also what is sent to this port, as an Agent does with each type it wants
    // or makes.
    void listen(Port port) {
        for (Port known : _ports) {
            if (known == port) {
                return;
            }
        }
        _ports.push_back(port);
        _channel->attach(this, Address(_address.paddr(), port));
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
        _channel->receive(buf, message);
        return true;
    }

    void stop() {
        for (Port port : _ports) {
            Channel::detach(this, Address(_address.paddr(), port));
        }
        Observer::stop();
    }

 private:
    void update(typename Channel::Observed *, typename Channel::Observer::Observing_Condition c,
                Buffer *buf) override {
        Observer::update(c, buf);
    }

    Channel *_channel;
    Address _address;
    std::vector<Port> _ports;
};

#endif  // COMMUNICATOR_H_
