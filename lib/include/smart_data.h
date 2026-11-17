/**
 * smart_data.h
 * INE5424
 *
 * Time-triggered publish-subscribe. A consumer broadcasts an Interest in a TEDS
 * type and period; every producer of that type answers with a Response on that
 * period. Nobody publishes unasked.
 *
 *   I = {origin, timestamp, type, period, MAC}   period in us
 *   R = {origin, timestamp, type, value, MAC}
 *
 * Origin, timestamp, type and MAC travel in the Protocol header, the type as
 * the destination port; the body is the kind and the period or value.
 *
 * A producer answers at the greatest common divisor of its consumers' periods,
 * so that each period is a multiple of it, and every consumer drops what comes
 * sooner than its own period. Periods are rounded up to whole multiples of
 * FASTEST_US, both when asked and when heard, so the GCD is one too and never
 * shorter than the answering thread can keep. A consumer repeats its interests every RENEW_MS
 * and a producer forgets one not heard for LEASE_MS.
 *
 * An interest goes to whom the consumer names: its own vehicle's MAC keeps it,
 * and the answers, inside the vehicle; BROADCAST lets them out.
 */

#ifndef SMART_DATA_H_
#define SMART_DATA_H_

#include <arpa/inet.h>
#include <time.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <numeric>
#include <thread>
#include <utility>
#include <vector>

#include "lib/include/communicator.h"
#include "lib/include/message.h"
#include "lib/include/utils/semaphore.h"

template <typename Channel>
class Smart_Data {
 public:
    typedef std::function<std::int32_t()> Reader;

    enum Kind : std::uint8_t { INTEREST = 1, RESPONSE = 2 };

    struct Interest {
        std::uint8_t kind;
        std::uint32_t period;
    } __attribute__((packed));

    struct Response {
        std::uint8_t kind;
        std::int32_t value;
    } __attribute__((packed));

    struct Reading {
        Message message;  // origin, timestamp, and the type as destination port
        std::uint32_t type;
        std::int32_t value;
    };

    static const unsigned int RENEW_MS = 1000;
    static const unsigned int LEASE_MS = 3 * RENEW_MS;
    // The answering thread sleeps in ms, so it answers no faster than that.
    static constexpr long long FASTEST_US = 1000;

    Smart_Data(Channel *channel, typename Channel::Address address)
            : _endpoint(channel, address), _interests(channel, address), _mac(address.paddr()) {
        _thread = std::thread(&Smart_Data::run, this);
        _listener = std::thread(&Smart_Data::listen, this);
    }

    ~Smart_Data() {
        stop();
    }

    Smart_Data(const Smart_Data &) = delete;
    Smart_Data &operator=(const Smart_Data &) = delete;

    void produce(std::uint32_t type, Reader read) {
        _lock.p();
        _interests.listen(type);
        _products.push_back(Product{type, read, 0, {}});
        _lock.v();
    }

    // Asked again, a type takes the new period and whom.
    void subscribe(std::uint32_t type, std::uint32_t period_us,
                   Ethernet::Address whom = Ethernet::Address::BROADCAST) {
        period_us = rounded(period_us);
        _lock.p();
        _endpoint.listen(type);
        bool known = false;
        for (Subscription &subscription : _subscriptions) {
            if (subscription.type == type) {
                subscription.period = period_us;
                subscription.whom = whom;
                known = true;
            }
        }
        if (!known) {
            _subscriptions.push_back(Subscription{type, period_us, whom});
        }
        _next_renew = 0;
        _lock.v();
        _wake.v();
    }

    // The next response of a subscribed type, no sooner than its period after
    // the last one from the same origin.
    bool receive(Reading *reading) {
        Message message;
        while (_endpoint.receive(&message)) {
            const unsigned char *data = static_cast<const unsigned char *>(message.data());
            std::uint32_t type = message.destination().port;
            if (message.size() == sizeof(Response) && data[0] == RESPONSE &&
                on_time(message, type)) {
                Response response;
                std::memcpy(&response, data, sizeof(response));
                reading->message = message;
                reading->type = type;
                reading->value = static_cast<std::int32_t>(ntohl(response.value));
                return true;
            }
        }
        return false;
    }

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
        _interests.stop();
        _listener.join();
        _endpoint.stop();
    }

    // The machine's synchronised time, in ns, and its place on the grid.
    static long long now() {
        return Channel::Clock::now();
    }
    static Position position() {
        return Channel::GPS::position();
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
        Ethernet::Address whom;
    };

    struct Consumer {
        Message::Destination who;
        std::uint32_t period;
        long long until;
    };

    struct Product {
        std::uint32_t type;
        Reader read;
        long long due;  // 0 while nobody is interested
        std::vector<Consumer> consumers;
    };

    // When the last response let through was due, per origin and type.
    struct Delivered {
        Message::Destination origin;
        std::uint32_t type;
        long long due;
    };

    struct Answer {
        std::uint32_t type;
        Ethernet::Address to;
        Reader read;
    };

    static long long now_us() {
        timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        return now.tv_sec * 1000000LL + now.tv_nsec / 1000;
    }

    // Compared on the origin's timestamps, which jitter: without the tenth of
    // slack, a producer answering on exactly this period would lose every other
    // response. The next one is due a period after the last was due, not after
    // it came, or with a fine GCD the slack would let in a tenth more.
    bool on_time(const Message &message, std::uint32_t type) {
        const Message::Origin &origin = message.origin();
        _lock.p();
        long long period = 0;
        for (const Subscription &subscription : _subscriptions) {
            if (subscription.type == type) {
                period = subscription.period * 1000LL;
            }
        }
        bool on_time = false;
        if (period > 0) {
            Delivered *last = nullptr;
            for (Delivered &delivered : _delivered) {
                if (delivered.type == type && delivered.origin.paddr == origin.paddr &&
                    delivered.origin.port == origin.port) {
                    last = &delivered;
                }
            }
            long long at = message.timestamp();
            if (last == nullptr) {
                _delivered.push_back(Delivered{origin, type, at});
                on_time = true;
            } else if (at >= last->due + period - period / 10) {
                // A period or more late, and the count starts again from it.
                last->due = at - last->due < 2 * period ? last->due + period : at;
                on_time = true;
            }
        }
        _lock.v();
        return on_time;
    }

    // Interests in what this agent makes, taken as they come, whether or not
    // its application ever reads.
    void listen() {
        Message message;
        while (_interests.receive(&message)) {
            const unsigned char *data = static_cast<const unsigned char *>(message.data());
            if (message.size() == sizeof(Interest) && data[0] == INTEREST) {
                Interest interest;
                std::memcpy(&interest, data, sizeof(interest));
                take(message.origin(), message.destination().port, ntohl(interest.period));
            }
        }
    }

    void take(const Message::Destination &who, std::uint32_t type, std::uint32_t period) {
        period = rounded(period);
        long long until = now_us() + LEASE_MS * 1000LL;
        _lock.p();
        for (Product &product : _products) {
            if (product.type != type) {
                continue;
            }
            bool known = false;
            for (Consumer &consumer : product.consumers) {
                if (consumer.who.paddr == who.paddr && consumer.who.port == who.port) {
                    consumer.period = period;
                    consumer.until = until;
                    known = true;
                }
            }
            if (!known) {
                product.consumers.push_back(Consumer{who, period, until});
            }
        }
        _lock.v();
        _wake.v();
    }

    // Up to a whole multiple of FASTEST_US, and at least one; down only if up
    // would not fit.
    static std::uint32_t rounded(std::uint32_t period) {
        long long whole = (static_cast<long long>(period) + FASTEST_US - 1) / FASTEST_US;
        whole = std::min(std::max(whole, 1LL), 0xFFFFFFFFLL / FASTEST_US);
        return static_cast<std::uint32_t>(whole * FASTEST_US);
    }

    static long long period_of(Product *product, long long now) {
        std::vector<Consumer> &consumers = product->consumers;
        consumers.erase(std::remove_if(consumers.begin(), consumers.end(),
                                       [now](const Consumer &c) { return c.until <= now; }),
                        consumers.end());
        long long period = 0;
        for (const Consumer &consumer : consumers) {
            period = std::gcd(period, static_cast<long long>(consumer.period));
        }
        return period;
    }

    // Inside the vehicle when every live consumer is in it.
    bool inside(const Product &product) const {
        for (const Consumer &consumer : product.consumers) {
            if (consumer.who.paddr != _mac) {
                return false;
            }
        }
        return true;
    }

    void run() {
        for (;;) {
            _asking.clear();
            _answering.clear();
            long long now = now_us();
            long long wake = now + RENEW_MS * 1000LL;
            _lock.p();
            if (!_running) {
                _lock.v();
                return;
            }
            if (!_subscriptions.empty()) {
                if (now >= _next_renew) {
                    _asking = _subscriptions;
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
                // A first or shorter interest is answered at once.
                if (product.due == 0 || product.due > now + period) {
                    product.due = now;
                }
                if (product.due <= now) {
                    Ethernet::Address to = inside(product) ? _mac : Ethernet::Address::BROADCAST;
                    _answering.push_back(Answer{product.type, to, product.read});
                    product.due += period;
                    if (product.due <= now) {
                        product.due = now + period;
                    }
                }
                wake = std::min(wake, product.due);
            }
            _lock.v();

            for (const Subscription &subscription : _asking) {
                Interest interest{INTEREST, htonl(subscription.period)};
                send(subscription.type, subscription.whom, &interest, sizeof(interest));
            }
            for (const Answer &answer : _answering) {
                Response response{RESPONSE, static_cast<std::int32_t>(htonl(answer.read()))};
                if (send(answer.type, answer.to, &response, sizeof(response))) {
                    _lock.p();
                    ++_sent;
                    _lock.v();
                }
            }

            long long left = wake - now_us();
            if (left > 0) {
                _wake.timed_p(static_cast<unsigned int>((left + 999) / 1000));
            }
        }
    }

    bool send(std::uint32_t type, const Ethernet::Address &to, const void *data,
              unsigned int size) {
        Message message(data, size);
        message.destination(to, type);
        return _endpoint.send(&message);
    }

    Communicator<Channel> _endpoint;   // the responses it asked for
    Communicator<Channel> _interests;  // the interests in what it makes
    const Ethernet::Address _mac;
    Semaphore _lock{1};
    Semaphore _wake{0};
    bool _running = true;
    unsigned int _sent = 0;
    long long _next_renew = 0;
    std::vector<Subscription> _subscriptions;
    std::vector<Product> _products;
    std::vector<Delivered> _delivered;
    // Only the answering thread touches these; members, so a turn of it does
    // not allocate.
    std::vector<Subscription> _asking;
    std::vector<Answer> _answering;
    std::thread _thread;
    std::thread _listener;
};

#endif  // SMART_DATA_H_
