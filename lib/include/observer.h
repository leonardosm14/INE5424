/**
 * observer.h
 * INE5424
 *
 * The two Observer x Observed pairs the API specification defines. The
 * conditional pair notifies synchronously and is how the NIC demultiplexes
 * frames by ethertype. The concurrent pair puts a queue and a semaphore between
 * the two sides, and is how a frame crosses from the receive thread to the
 * application thread sitting in Communicator::receive.
 *
 * Copyright (c) 2026. All rights reserved.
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
    // Nothing owns or deletes an observer through this interface, so a
    // protected destructor says so without paying for a virtual one.
    ~Conditional_Data_Observer() {
    }
};

template <typename T, typename Condition>
class Conditionally_Data_Observed {
 public:
    // Observers here are protocols, keyed by ethertype, and this stage has one.
    // The room is for the protocols the later stages layer on top of it.
    static const unsigned int MAX_OBSERVERS = 8;

    typedef Conditional_Data_Observer<T, Condition> Observer;
    typedef Ordered_List<Observer, Condition, MAX_OBSERVERS> Observers;

    void attach(Observer *o, Condition c) {
        std::lock_guard<std::mutex> lock(_mutex);
        if (!_observers.insert(o, c)) {
            throw std::length_error("more observers than this observed can hold");
        }
    }

    void detach(Observer *o, Condition c) {
        std::lock_guard<std::mutex> lock(_mutex);
        _observers.remove(o, c);
    }

    // Notifying holds the same lock as detach(), so an observer that has left is
    // never called. It may be destroyed as soon as detach() returns, and frames
    // keep arriving until then. Safe to hold because this path locks
    // outwards-in and never waits on another thread.
    //
    // The loop stops at the first match: demultiplexing by ethertype is
    // one-to-one, and this pair has no holder count to share a buffer with a
    // second reader, so two of them would each free the same slot.
    bool notify(Condition c, T *d) {
        std::lock_guard<std::mutex> lock(_mutex);
        for (auto o = _observers.begin(); o != _observers.end(); ++o) {
            if (o->rank() == c) {
                o->object()->update(this, c, d);
                return true;
            }
        }
        return false;
    }

 protected:
    ~Conditionally_Data_Observed() {
    }

 private:
    Observers _observers;
    std::mutex _mutex;
};

template <typename D, typename C = void>
class Concurrent_Observer;

template <typename D, typename C = void>
class Concurrent_Observed {
    friend class Concurrent_Observer<D, C>;

 public:
    static const unsigned int MAX_OBSERVERS = 8;

    typedef D Observed_Data;
    typedef C Observing_Condition;
    typedef Concurrent_Observer<D, C> Observer;
    typedef Ordered_List<Observer, C, MAX_OBSERVERS> Observers;

    Concurrent_Observed() {
    }
    ~Concurrent_Observed() {
    }

    // Throws rather than returning a code: attaching happens while a process is
    // building its stack, never on the data path, and an end-point constructor
    // has nothing useful to do with a failure anyway.
    void attach(Observer *o, C c) {
        std::lock_guard<std::mutex> lock(_mutex);
        if (!_observers.insert(o, c)) {
            throw std::length_error("more observers than this observed can hold");
        }
    }

    void detach(Observer *o, C c) {
        std::lock_guard<std::mutex> lock(_mutex);
        _observers.remove(o, c);
    }

    bool notify(C c, D *d) {
        return deliver(c, d, false);
    }

    // Every observer, whatever condition it took. The protocol's logical
    // broadcast address ends up here.
    bool notify_all(C c, D *d) {
        return deliver(c, d, true);
    }

 private:
    // Locked for the same reason as the conditional pair: detach(), and the
    // destruction right behind it, must not overlap a notification.
    bool deliver(C c, D *d, bool everyone) {
        std::lock_guard<std::mutex> lock(_mutex);
        unsigned int takers = 0;
        for (auto o = _observers.begin(); o != _observers.end(); ++o) {
            if (everyone || o->rank() == c) {
                ++takers;
            }
        }
        if (takers == 0) {
            return false;
        }
        // The first taker inherits the reference the pool took, so only the
        // extra ones add to the count, and they are added before anybody wakes
        // up. Otherwise an early reader could free the buffer back to the pool
        // while the observers behind it had not been told yet.
        if (takers > 1) {
            d->hold(takers - 1);
        }
        for (auto o = _observers.begin(); o != _observers.end(); ++o) {
            if (everyone || o->rank() == c) {
                o->object()->update(this, c, d);
            }
        }
        return true;
    }

    Observers _observers;
    std::mutex _mutex;
};

template <typename D, typename C>
class Concurrent_Observer {
    friend class Concurrent_Observed<D, C>;

 public:
    typedef D Observed_Data;
    typedef C Observing_Condition;

    // Must be larger than the pool these items come from, and stack.h asserts
    // it: a failed insert would drop the item but still post the semaphore, and
    // the reader would wake to an empty queue and take it for a stop.
    static const unsigned int QUEUE_SIZE = 128;

    Concurrent_Observer() : _semaphore(0) {
    }

    // Joins the two signatures the specification uses: three arguments in
    // Communicator, two here. Without it nothing could call Communicator's.
    virtual void update(Concurrent_Observed<D, C> *, C c, D *d) {
        update(c, d);
    }

    void update(C, D *d) {
        _data.insert(d);
        _semaphore.v();
    }

    D *updated() {
        _semaphore.p();
        return _data.remove();
    }

    // Wakes a thread blocked in updated(), which finds the queue empty, gets
    // null from remove() and can leave. The null is the signal, so nothing has
    // to be inserted: only the semaphore is touched.
    void stop() {
        _semaphore.v();
    }

    ~Concurrent_Observer() {
    }

 private:
    Semaphore _semaphore;
    List<D, QUEUE_SIZE> _data;
};

#endif  // OBSERVER_H_
