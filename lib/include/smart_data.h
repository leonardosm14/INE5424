/**
 * smart_data.h
 * INE5424
 *
 * Time-triggered publish-subscribe. A consumer broadcasts an Interest in a TEDS
 * type and period; every producer of that type answers with a Response on that
 * period. Nobody publishes unasked.
 *
 *   I = {origin, timestamp, type, period}   period in us
 *   R = {origin, timestamp, type, value}
 *
 * Origin, timestamp and type travel in the Protocol header, the type as the
 * destination port; the body is the kind and the period or value.
 *
 * A producer answers at the greatest common divisor of its consumers' periods,
 * so that each period is a multiple of it, and every consumer drops what comes
 * sooner than its own period. A consumer repeats its interests every RENEW_MS
 * and a producer forgets one not heard for LEASE_MS.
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

    Smart_Data(Channel *channel, typename Channel::Address address) : _endpoint(channel, address) {
        _thread = std::thread(&Smart_Data::run, this);
    }

    ~Smart_Data() {
        stop();
    }

    Smart_Data(const Smart_Data &) = delete;
    Smart_Data &operator=(const Smart_Data &) = delete;

    void produce(std::uint32_t type, Reader read) {
        _endpoint.listen(type);
        _lock.p();
        _products.push_back(Product{type, read, 0, {}});
        _lock.v();
    }

    // Asked again, a type takes the new period.
    void subscribe(std::uint32_t type, std::uint32_t period_us) {
        _endpoint.listen(type);
        _lock.p();
        bool known = false;
        for (Subscription &subscription : _subscriptions) {
            if (subscription.type == type) {
                subscription.period = period_us;
                known = true;
            }
        }
        if (!known) {
            _subscriptions.push_back(Subscription{type, period_us});
        }
        _next_renew = 0;
        _lock.v();
        _wake.v();
    }

    // The next response of a subscribed type, no sooner than its period after
    // the last one from the same origin. Interests are taken in here, so even
    // an agent that only produces must keep calling it.
    bool receive(Reading *reading) {
        Message message;
        while (_endpoint.receive(&message)) {
            const unsigned char *data = static_cast<const unsigned char *>(message.data());
            std::uint32_t type = message.destination().port;
            if (message.size() == sizeof(Interest) && data[0] == INTEREST) {
                Interest interest;
                std::memcpy(&interest, data, sizeof(interest));
                take(message.origin(), type, ntohl(interest.period));
            } else if (message.size() == sizeof(Response) && data[0] == RESPONSE &&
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

    // The last response let through, per origin and type.
    struct Delivered {
        Message::Destination origin;
        std::uint32_t type;
        long long timestamp;
    };

    static long long now_us() {
        timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        return now.tv_sec * 1000000LL + now.tv_nsec / 1000;
    }

    // Compared on the origin's timestamps, which jitter: without the tenth of
    // slack, a producer answering on exactly this period would lose every other
    // response.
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
            if (last == nullptr) {
                _delivered.push_back(Delivered{origin, type, message.timestamp()});
                on_time = true;
            } else if (message.timestamp() - last->timestamp >= period - period / 10) {
                last->timestamp = message.timestamp();
                on_time = true;
            }
        }
        _lock.v();
        return on_time;
    }

    void take(const Message::Destination &who, std::uint32_t type, std::uint32_t period) {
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

    // GCD of the live consumers' periods, 0 when there are none: 10 and 5 ms
    // give 5, 7 and 13 give 1.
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

    void run() {
        for (;;) {
            std::vector<std::pair<std::uint32_t, Interest>> interests;
            std::vector<std::pair<std::uint32_t, Reader>> due;
            long long now = now_us();
            long long wake = now + RENEW_MS * 1000LL;
            _lock.p();
            if (!_running) {
                _lock.v();
                return;
            }
            if (!_subscriptions.empty()) {
                if (now >= _next_renew) {
                    for (const Subscription &s : _subscriptions) {
                        interests.emplace_back(s.type, Interest{INTEREST, htonl(s.period)});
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
                // A first or shorter interest is answered at once.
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
                wake = std::min(wake, product.due);
            }
            _lock.v();

            for (const auto &interest : interests) {
                send(interest.first, &interest.second, sizeof(interest.second));
            }
            for (const auto &product : due) {
                Response response{RESPONSE, static_cast<std::int32_t>(htonl(product.second()))};
                if (send(product.first, &response, sizeof(response))) {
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

    bool send(std::uint32_t type, const void *data, unsigned int size) {
        Message message(data, size);
        message.destination(Ethernet::Address::BROADCAST, type);
        return _endpoint.send(&message);
    }

    Communicator<Channel> _endpoint;
    Semaphore _lock{1};
    Semaphore _wake{0};
    bool _running = true;
    unsigned int _sent = 0;
    long long _next_renew = 0;
    std::vector<Subscription> _subscriptions;
    std::vector<Product> _products;
    std::vector<Delivered> _delivered;
    std::thread _thread;
};

#endif  // SMART_DATA_H_
