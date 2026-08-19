/**
 * observer.h
 * INE5424
 *
 * Conditional Observer x Conditionally Observed:
 * pattern used by NIC to demux received data to
 * whoever attached for a matching Condition (e.g. an Ethernet protocol
 * number), notifying them synchronously as soon as data arrives.
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef OBSERVER_H_
#define OBSERVER_H_

#include <list>
#include <pthread.h>

template <typename T, typename Condition = void>
class Conditionally_Data_Observed;

template <typename T, typename Condition = void>
class Conditional_Data_Observer {
 public:
    Conditional_Data_Observer() {
    }
    virtual ~Conditional_Data_Observer() {
    }

    virtual void update(Conditionally_Data_Observed<T, Condition> *observed, Condition c, T *d) = 0;
};

template <typename T, typename Condition>
class Conditionally_Data_Observed {
 public:
    typedef Conditional_Data_Observer<T, Condition> Observer;

    Conditionally_Data_Observed() {
        pthread_mutex_init(&_mutex, nullptr);
    }

    ~Conditionally_Data_Observed() {
        pthread_mutex_destroy(&_mutex);
    }

    // attach/detach/notify may be called concurrently: attach/detach from the
    // owner's thread, notify from the transport's notification thread.
    void attach(Observer *o, Condition c) {
        pthread_mutex_lock(&_mutex);
        _observers.push_back(Entry{o, c});
        pthread_mutex_unlock(&_mutex);
    }

    void detach(Observer *o, Condition c) {
        pthread_mutex_lock(&_mutex);
        _observers.remove_if(
                [o, c](const Entry &e) { return e.observer == o && e.condition == c; });
        pthread_mutex_unlock(&_mutex);
    }

    // Notifies every observer attached to condition c, returning whether at
    // least one was found (so callers can free unclaimed data).
    bool notify(Condition c, T *d) {
        pthread_mutex_lock(&_mutex);
        bool notified = false;
        for (auto &e : _observers) {
            if (e.condition == c) {
                e.observer->update(this, c, d);
                notified = true;
            }
        }
        pthread_mutex_unlock(&_mutex);
        return notified;
    }

 private:
    struct Entry {
        Observer *observer;
        Condition condition;
    };

    std::list<Entry> _observers;
    pthread_mutex_t _mutex;
};

#endif  // OBSERVER_H_
