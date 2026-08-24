/**
 * observer.h
 * INE5424
 *
 * The two Observer x Observed pairs the API specification defines.
 * The conditional pair notifies synchronously and is how the NIC demultiplexes
 * frames by ethertype. The concurrent pair decouples the notifier from the
 * observer through a semaphore and a queue, and is how a frame crosses from the
 * receive thread to the application thread blocked in Communicator::receive.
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
    // Observers are never owned nor deleted through this interface; a protected
    // destructor states that instead of paying for a virtual one.
    ~Conditional_Data_Observer() {
    }
};

template <typename T, typename Condition>
class Conditionally_Data_Observed {
 public:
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

    // The notification happens under the same lock as detach(), so an observer
    // that has left is never called: the layer above destroys its observer as
    // soon as detach() returns, and frames keep arriving until the very end.
    // Holding it is safe because the locks on this path are only ever taken
    // outwards-in - this one, then the one of the layer above, then the buffer
    // pool - and nothing on it waits for another thread.
    // One observer per condition, and the loop stops at it. Demultiplexing by
    // ethertype is 1:1 by design - a protocol owns its number - and this pair
    // has no holder count to lend a buffer to a second reader the way the
    // concurrent one does: two of them on the same condition would each release
    // the same slot. Stopping makes that a stated policy instead of a silent
    // double release.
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

    // Every observer, whatever condition it registered for: the logical
    // broadcast address of the protocol above resolves to this.
    bool notify_all(C c, D *d) {
        return deliver(c, d, true);
    }

 private:
    // Under the lock, for the same reason as the conditional pair: detach() and
    // the destruction that follows it must not overlap a notification.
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
        // The reference the pool took when it handed the buffer out is passed on
        // to the first taker, so only the extra ones add to the count - and they
        // are added before anybody is woken. An observer released early would
        // otherwise read, free, and return the buffer to the pool while the ones
        // after it in the list had not been told about it yet.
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

    // Has to exceed the pool the queued items come from. An insert that failed
    // would drop the item while still ringing the bell, and the reader would
    // read nothing and conclude that it had been told to stop.
    static const unsigned int QUEUE_SIZE = 64;

    Concurrent_Observer() : _semaphore(0) {
    }

    // Where a notification arrives. The specification writes this three-argument
    // form in Communicator and the two-argument one here, and this is what joins
    // them - the same shape the conditional pair already uses. Without it the
    // member it declares in Communicator could never be called by anything.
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

    // Releases a thread blocked in updated(), which then finds no data and can
    // leave. Only the semaphore is touched: the queue has a single producer, the
    // notifying thread, and a second one inserting would race it.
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
