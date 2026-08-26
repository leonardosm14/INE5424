/**
 * list.h
 * INE5424
 *
 * The two containers the API specification names. Ordered_List holds observers
 * indexed by the condition they registered for; List is the queue a
 * Concurrent_Observer hands data through. Both have a fixed capacity, so the
 * data path never allocates.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef UTILS_LIST_H_
#define UTILS_LIST_H_

#include <atomic>

template <typename T, typename C, unsigned int MAX>
class Ordered_List {
 public:
    class Element {
     public:
        T *object() const {
            return _object;
        }
        C rank() const {
            return _rank;
        }

     private:
        friend class Ordered_List;
        T *_object;
        C _rank;
    };

    Ordered_List() : _size(0) {
    }

    bool insert(T *object, C rank) {
        if (_size == MAX) {
            return false;
        }
        _element[_size]._object = object;
        _element[_size]._rank = rank;
        ++_size;
        return true;
    }

    void remove(T *object, C rank) {
        for (unsigned int i = 0; i < _size; ++i) {
            if (_element[i]._object == object && _element[i]._rank == rank) {
                _element[i] = _element[_size - 1];
                --_size;
                return;
            }
        }
    }

    const Element *begin() const {
        return _element;
    }
    const Element *end() const {
        return _element + _size;
    }

 private:
    Element _element[MAX];
    unsigned int _size;
};

// Single producer, single consumer ring. The receive thread inserts and the
// application thread removes; the semaphore beside it does the counting, so the
// two never need a lock between them. The release store on _tail is what
// publishes the slot, paired with the acquire load the consumer does on it.
template <typename T, unsigned int MAX>
class List {
 public:
    List() : _head(0), _tail(0) {
    }

    bool insert(T *item) {
        unsigned int tail = _tail.load(std::memory_order_relaxed);
        unsigned int next = (tail + 1) % MAX;
        if (next == _head.load(std::memory_order_acquire)) {
            return false;
        }
        _item[tail] = item;
        _tail.store(next, std::memory_order_release);
        return true;
    }

    T *remove() {
        unsigned int head = _head.load(std::memory_order_relaxed);
        if (head == _tail.load(std::memory_order_acquire)) {
            return nullptr;
        }
        T *item = _item[head];
        _head.store((head + 1) % MAX, std::memory_order_release);
        return item;
    }

 private:
    T *_item[MAX];
    std::atomic<unsigned int> _head;
    std::atomic<unsigned int> _tail;
};

#endif  // UTILS_LIST_H_
