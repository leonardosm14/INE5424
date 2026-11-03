/**
 * observer.h
 * INE5424
 *
 * The API's two Observer x Observed pairs. The conditional pair notifies on
 * the caller's thread (NIC to Protocol, by ethertype). The concurrent pair
 * queues the data and posts a semaphore, which is how a frame crosses from the
 * receive thread to the thread blocked in Communicator::receive().
 */

#ifndef OBSERVER_H_
#define OBSERVER_H_

#include <stdexcept>

#include "lib/include/utils/list.h"
#include "lib/include/utils/semaphore.h"

template <typename T, typename Condition = void>
class Conditionally_Data_Observed;

template <typename T, typename Condition = void>
class Conditional_Data_Observer {
 public:
    virtual void update(Conditionally_Data_Observed<T, Condition> *observed, Condition c, T *d) = 0;

 protected:
    ~Conditional_Data_Observer() {
    }
};

template <typename T, typename Condition>
class Conditionally_Data_Observed {
 public:
    typedef Conditional_Data_Observer<T, Condition> Observer;

    void attach(Observer *o, Condition c) {
        _lock.p();
        bool inserted = _observers.insert(o, c);
        _lock.v();
        if (!inserted) {
            throw std::length_error("too many observers");
        }
    }

    void detach(Observer *o, Condition c) {
        _lock.p();
        _observers.remove(o, c);
        _lock.v();
    }

    // Locked like detach(), so an observer that left is never called. One
    // observer per condition: the buffer has a single holder here.
    bool notify(Condition c, T *d) {
        _lock.p();
        Observer *taker = nullptr;
        for (const auto &o : _observers) {
            if (o.rank == c) {
                taker = o.object;
                break;
            }
        }
        if (taker != nullptr) {
            taker->update(this, c, d);
        }
        _lock.v();
        return taker != nullptr;
    }

 protected:
    ~Conditionally_Data_Observed() {
    }

 private:
    Ordered_List<Observer, Condition, 8> _observers;
    Semaphore _lock{1};
};

template <typename D, typename C = void>
class Concurrent_Observer;

template <typename D, typename C = void>
class Concurrent_Observed {
 public:
    typedef D Observed_Data;
    typedef C Observing_Condition;
    typedef Concurrent_Observer<D, C> Observer;

    void attach(Observer *o, C c) {
        _lock.p();
        bool inserted = _observers.insert(o, c);
        _lock.v();
        if (!inserted) {
            throw std::length_error("too many observers");
        }
    }

    void detach(Observer *o, C c) {
        _lock.p();
        _observers.remove(o, c);
        _lock.v();
    }

    bool notify(C c, D *d) {
        return deliver(c, d, false);
    }

    // Every observer once, whatever its conditions.
    bool notify_all(C c, D *d) {
        return deliver(c, d, true);
    }

 private:
    // An observer may be here under several conditions; to everyone it goes
    // once, at its first one.
    bool takes(const typename Ordered_List<Observer, C, 8>::Element *o, C c, bool everyone) {
        if (!everyone) {
            return o->rank == c;
        }
        for (const auto *before = _observers.begin(); before != o; ++before) {
            if (before->object == o->object) {
                return false;
            }
        }
        return true;
    }

    bool deliver(C c, D *d, bool everyone) {
        _lock.p();
        unsigned int takers = 0;
        for (const auto &o : _observers) {
            takers += takes(&o, c, everyone) ? 1 : 0;
        }
        if (takers > 0) {
            // Counted before anyone wakes, so an early reader cannot free it.
            d->hold(takers - 1);
            for (const auto &o : _observers) {
                if (takes(&o, c, everyone)) {
                    o.object->update(this, c, d);
                }
            }
        }
        _lock.v();
        return takers > 0;
    }

    Ordered_List<Observer, C, 8> _observers;
    Semaphore _lock{1};
};

template <typename D, typename C>
class Concurrent_Observer {
 public:
    typedef D Observed_Data;
    typedef C Observing_Condition;

    // Larger than any buffer pool, so an insert never fails.
    static const unsigned int QUEUE_SIZE = 128;

    virtual ~Concurrent_Observer() {
    }

    virtual void update(Concurrent_Observed<D, C> *, C c, D *d) {
        update(c, d);
    }

    void update(C, D *d) {
        _data.insert(d);
        _semaphore.v();
    }

    // Blocks until there is data; nullptr once stop() was called and the
    // queue is empty. Whoever gets nullptr posts again, so stop() releases
    // every thread blocked here, not just one.
    D *updated() {
        _semaphore.p();
        D *d = _data.remove();
        if (d == nullptr) {
            _semaphore.v();
        }
        return d;
    }

    void stop() {
        _semaphore.v();
    }

 private:
    Semaphore _semaphore{0};
    List<D, QUEUE_SIZE> _data;
};

#endif  // OBSERVER_H_
