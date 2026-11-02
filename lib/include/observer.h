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

#include <mutex>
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
        std::lock_guard<std::mutex> lock(_mutex);
        if (!_observers.insert(o, c)) {
            throw std::length_error("too many observers");
        }
    }

    void detach(Observer *o, Condition c) {
        std::lock_guard<std::mutex> lock(_mutex);
        _observers.remove(o, c);
    }

    // Locked like detach(), so an observer that left is never called. One
    // observer per condition: the buffer has a single holder here.
    bool notify(Condition c, T *d) {
        std::lock_guard<std::mutex> lock(_mutex);
        for (const auto &o : _observers) {
            if (o.rank == c) {
                o.object->update(this, c, d);
                return true;
            }
        }
        return false;
    }

 protected:
    ~Conditionally_Data_Observed() {
    }

 private:
    Ordered_List<Observer, Condition, 8> _observers;
    std::mutex _mutex;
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
        std::lock_guard<std::mutex> lock(_mutex);
        if (!_observers.insert(o, c)) {
            throw std::length_error("too many observers");
        }
    }

    void detach(Observer *o, C c) {
        std::lock_guard<std::mutex> lock(_mutex);
        _observers.remove(o, c);
    }

    bool notify(C c, D *d) {
        return deliver(c, d, false);
    }

    // Every observer, whatever its condition.
    bool notify_all(C c, D *d) {
        return deliver(c, d, true);
    }

 private:
    bool deliver(C c, D *d, bool everyone) {
        std::lock_guard<std::mutex> lock(_mutex);
        unsigned int takers = 0;
        for (const auto &o : _observers) {
            takers += (everyone || o.rank == c) ? 1 : 0;
        }
        if (takers == 0) {
            return false;
        }
        // Counted before anyone wakes, so an early reader cannot free it.
        d->hold(takers - 1);
        for (const auto &o : _observers) {
            if (everyone || o.rank == c) {
                o.object->update(this, c, d);
            }
        }
        return true;
    }

    Ordered_List<Observer, C, 8> _observers;
    std::mutex _mutex;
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
    // queue is empty.
    D *updated() {
        _semaphore.p();
        return _data.remove();
    }

    void stop() {
        _semaphore.v();
    }

 private:
    Semaphore _semaphore{0};
    List<D, QUEUE_SIZE> _data;
};

#endif  // OBSERVER_H_
