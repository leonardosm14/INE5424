/**
 * list.h
 * INE5424
 *
 * The two containers the API names, both fixed-size so the data path never
 * allocates: Ordered_List keeps observers by condition, List is a bounded queue.
 */

#ifndef UTILS_LIST_H_
#define UTILS_LIST_H_

#include "lib/include/utils/semaphore.h"

template <typename T, typename C, unsigned int MAX>
class Ordered_List {
 public:
    struct Element {
        T *object;
        C rank;
    };

    bool insert(T *object, C rank) {
        if (_size == MAX) {
            return false;
        }
        _element[_size++] = Element{object, rank};
        return true;
    }

    void remove(T *object, C rank) {
        for (unsigned int i = 0; i < _size; ++i) {
            if (_element[i].object == object && _element[i].rank == rank) {
                _element[i] = _element[--_size];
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
    unsigned int _size = 0;
};

// A ring that holds MAX - 1 items; remove() gives nullptr when it is empty.
template <typename T, unsigned int MAX>
class List {
 public:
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
    unsigned int _head = 0;
    unsigned int _tail = 0;
    Semaphore _mutex{1};
};

#endif  // UTILS_LIST_H_
