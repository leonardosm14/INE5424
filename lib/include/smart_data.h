/**
 * smart_data.h
 * INE5424
 *
 * Time-triggered publish-subscribe over a Communicator. Nobody publishes on
 * their own: a consumer broadcasts an Interest in a TEDS type with the period
 * it wants, and every producer of that type that hears it answers with a
 * Response on that period until the interest is no longer repeated.
 *
 *   I = {origin, timestamp, type, period}   period in us
 *   R = {origin, timestamp, type, value}
 *
 * Origin and timestamp already travel in the Protocol header; type, period and
 * value go at the start of the payload, in network order.
 *
 * A producer answers several consumers of one type at the shortest period any
 * of them asked for, which satisfies all of them. A consumer repeats its
 * interests every RENEW_MS, and a producer forgets one not heard for LEASE_MS,
 * so a consumer that stops, crashes or drives away stops being answered.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef SMART_DATA_H_
#define SMART_DATA_H_

#include <arpa/inet.h>
#include <time.h>

#include <cstdint>
#include <cstring>
#include <functional>
#include <thread>
#include <utility>
#include <vector>

#include "lib/include/communicator.h"
#include "lib/include/message.h"
#include "lib/include/utils/semaphore.h"

template <typename Channel>
class Smart_Data {
 public:
    typedef typename Channel::Address Address;
    typedef std::function<std::int32_t()> Reader;

    enum Kind : std::uint8_t { INTEREST = 1, RESPONSE = 2 };

    struct Interest {
        std::uint8_t kind;
        std::uint32_t type;
        std::uint32_t period;
    } __attribute__((packed));

    struct Response {
        std::uint8_t kind;
        std::uint32_t type;
        std::int32_t value;
    } __attribute__((packed));

    // A response as the application gets it: the message carries the origin
    // and the timestamp, type and value come out of the payload.
    struct Reading {
        Message message;
        std::uint32_t type;
        std::int32_t value;
    };

    static const unsigned int RENEW_MS = 1000;
    static const unsigned int LEASE_MS = 3 * RENEW_MS;

    // Blocks, like the end-point it builds, until the machine's clock is
    // synchronised.
    Smart_Data(Channel *channel, Address address)
            : _endpoint(channel, address), _running(true), _sent(0), _next_renew(0) {
        _thread = std::thread(&Smart_Data::run, this);
    }

    ~Smart_Data() {
        stop();
    }

    Smart_Data(const Smart_Data &) = delete;
    Smart_Data &operator=(const Smart_Data &) = delete;

    // Answers interests in `type` with whatever `read` returns at the time.
    void produce(std::uint32_t type, Reader read) {
        _lock.p();
        _products.push_back(Product{type, read, 0, {}});
        _lock.v();
    }

    void subscribe(std::uint32_t type, std::uint32_t period_us) {
        _lock.p();
        _subscriptions.push_back(Subscription{type, period_us});
        _next_renew = 0;
        _lock.v();
        _wake.v();
    }

    // The next response in a subscribed type. Interests are taken in here too,
    // so an agent that only produces still has to keep calling it. False once
    // stopped.
    bool receive(Reading *reading) {
        Message message;
        while (_endpoint.receive(&message)) {
            const unsigned char *data = static_cast<const unsigned char *>(message.data());
            if (message.size() >= sizeof(Interest) && data[0] == INTEREST) {
                Interest interest;
                std::memcpy(&interest, data, sizeof(interest));
                take(message.origin(), ntohl(interest.type), ntohl(interest.period));
                continue;
            }
            if (message.size() < sizeof(Response) || data[0] != RESPONSE) {
                continue;
            }
            Response response;
            std::memcpy(&response, data, sizeof(response));
            std::uint32_t type = ntohl(response.type);
            if (!subscribed(type)) {
                continue;
            }
            reading->message = message;
            reading->type = type;
            reading->value = static_cast<std::int32_t>(ntohl(static_cast<std::uint32_t>(
                    response.value)));
            return true;
        }
        return false;
    }

    // No more interests nor responses go out, and receive() returns false once
    // what already arrived is read.
    void stop() {
        _lock.p();
        bool was_running = _running;
        _running = false;
        _lock.v();
        if (!was_running) {
            return;
        }
        _wake.v();
        _thread.join();
        _endpoint.stop();
    }

    long long now() const {
        return _endpoint.now();
    }

    Position position() const {
        return _endpoint.position();
    }

    unsigned int sent() {
        _lock.p();
        unsigned int sent = _sent;
        _lock.v();
        return sent;
    }

 private:
    struct Subscription {
        std::uint32_t type;
        std::uint32_t period;
    };

    struct Consumer {
        Message::Destination who;
        std::uint32_t period;
        long long until;
    };

    struct Product {
        std::uint32_t type;
        Reader read;
        long long due;
        std::vector<Consumer> consumers;
    };

    static long long monotonic_us() {
        timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        return static_cast<long long>(now.tv_sec) * 1000000 + now.tv_nsec / 1000;
    }

    bool subscribed(std::uint32_t type) {
        _lock.p();
        bool found = false;
        for (const Subscription &subscription : _subscriptions) {
            found |= subscription.type == type;
        }
        _lock.v();
        return found;
    }

    void take(const Message::Origin &origin, std::uint32_t type, std::uint32_t period) {
        if (period == 0) {
            return;
        }
        long long until = monotonic_us() + LEASE_MS * 1000LL;
        _lock.p();
        for (Product &product : _products) {
            if (product.type != type) {
                continue;
            }
            bool known = false;
            for (Consumer &consumer : product.consumers) {
                if (consumer.who.paddr == origin.paddr && consumer.who.port == origin.port) {
                    consumer.period = period;
                    consumer.until = until;
                    known = true;
                }
            }
            if (!known) {
                product.consumers.push_back(Consumer{origin, period, until});
            }
        }
        _lock.v();
        _wake.v();
    }

    // Under _lock. The shortest period among the consumers still renewing, 0
    // when there is none.
    static std::uint32_t period_of(Product *product, long long now) {
        std::uint32_t shortest = 0;
        std::vector<Consumer> &consumers = product->consumers;
        for (unsigned int i = 0; i < consumers.size();) {
            if (consumers[i].until <= now) {
                consumers.erase(consumers.begin() + i);
                continue;
            }
            if (shortest == 0 || consumers[i].period < shortest) {
                shortest = consumers[i].period;
            }
            ++i;
        }
        return shortest;
    }

    void run() {
        for (;;) {
            std::vector<Interest> interests;
            std::vector<std::pair<std::uint32_t, Reader>> due;

            _lock.p();
            if (!_running) {
                _lock.v();
                return;
            }
            long long now = monotonic_us();
            long long wake = now + RENEW_MS * 1000LL;
            if (!_subscriptions.empty()) {
                if (now >= _next_renew) {
                    for (const Subscription &subscription : _subscriptions) {
                        interests.push_back(Interest{INTEREST, htonl(subscription.type),
                                                     htonl(subscription.period)});
                    }
                    _next_renew = now + RENEW_MS * 1000LL;
                }
                wake = _next_renew;
            }
            for (Product &product : _products) {
                long long period = period_of(&product, now);
                if (period == 0) {
                    product.due = 0;
                    continue;
                }
                // A first interest, or a shorter one, is answered at once.
                if (product.due == 0 || product.due > now + period) {
                    product.due = now;
                }
                if (product.due <= now) {
                    due.emplace_back(product.type, product.read);
                    product.due += period;
                    if (product.due <= now) {
                        product.due = now + period;
                    }
                }
                if (product.due < wake) {
                    wake = product.due;
                }
            }
            _lock.v();

            for (const Interest &interest : interests) {
                send(&interest, sizeof(interest));
            }
            for (const std::pair<std::uint32_t, Reader> &product : due) {
                Response response{RESPONSE, htonl(product.first),
                                  static_cast<std::int32_t>(
                                          htonl(static_cast<std::uint32_t>(product.second())))};
                if (send(&response, sizeof(response))) {
                    _lock.p();
                    ++_sent;
                    _lock.v();
                }
            }

            long long left = wake - monotonic_us();
            if (left > 0) {
                _wake.timed_p(static_cast<unsigned int>((left + 999) / 1000));
            }
        }
    }

    bool send(const void *data, unsigned int size) {
        Message message(data, size);
        return _endpoint.send(&message);
    }

    Communicator<Channel> _endpoint;
    Semaphore _lock{1};
    Semaphore _wake{0};
    bool _running;
    unsigned int _sent;
    long long _next_renew;
    std::vector<Subscription> _subscriptions;
    std::vector<Product> _products;
    std::thread _thread;
};

#endif  // SMART_DATA_H_
