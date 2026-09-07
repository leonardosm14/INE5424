/**
 * semaphore.h
 * INE5424
 *
 * Counting semaphore over POSIX sem_t, named p() and v() after the API
 * specification. It wraps sem_t and not a mutex because sem_post is
 * async-signal-safe, and the SIGIO handler has to call it.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef LIB_INCLUDE_UTILS_SEMAPHORE_H_
#define LIB_INCLUDE_UTILS_SEMAPHORE_H_

#include <semaphore.h>

#include <cerrno>

// sem_init, sem_post and sem_destroy go unchecked. None of them can fail the
// way this project uses them: every semaphore is built with 0, and the counts
// stay in the tens, nowhere near SEM_VALUE_MAX.
class Semaphore {
 public:
    explicit Semaphore(unsigned int value = 0) {
        sem_init(&_semaphore, 0, value);
    }

    ~Semaphore() {
        sem_destroy(&_semaphore);
    }

    Semaphore(const Semaphore &) = delete;
    Semaphore &operator=(const Semaphore &) = delete;

    // A signal delivered to the blocked thread returns EINTR without taking a
    // unit, so resume the wait instead of treating it as an acquisition.
    void p() {
        while (sem_wait(&_semaphore) == -1 && errno == EINTR) {
        }
    }

    void v() {
        sem_post(&_semaphore);
    }

 private:
    sem_t _semaphore;
};

#endif  // LIB_INCLUDE_UTILS_SEMAPHORE_H_
