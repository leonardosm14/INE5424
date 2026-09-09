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

#include "lib/include/utils/semaphore.h"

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
// application thread removes; a semaphore guards _head/_tail themselves, since
// each side reads the index the other side writes.
template <typename T, unsigned int MAX>
class List {
 public:
    List() : _head(0), _tail(0) {
    }

    bool insert(T *item) {
        _mutex.p();
        unsigned int next = (_tail + 1) % MAX;
        bool inserted = next != _head;
        if (inserted) {
            _item[_tail] = item;
            _tail = next;
        }
        _mutex.v();
        return inserted;
    }

    T *remove() {
        _mutex.p();
        T *item = nullptr;
        if (_head != _tail) {
            item = _item[_head];
            _head = (_head + 1) % MAX;
        }
        _mutex.v();
        return item;
    }

 private:
    T *_item[MAX];
    unsigned int _head;
    unsigned int _tail;
    Semaphore _mutex{1};
};

#endif  // UTILS_LIST_H_
