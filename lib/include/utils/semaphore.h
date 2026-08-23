/**
 * semaphore.h
 * INE5424
 *
 * Counting semaphore over POSIX sem_t, with the p()/v() names the project's API
 * specification uses. sem_post() is the only thread-synchronisation primitive
 * that signal-safety(7) lists as async-signal-safe - sem_wait() and the whole
 * pthread_mutex family are absent - which is why the SIGIO handler can use it to
 * hand work over to a thread.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef UTILS_SEMAPHORE_H_
#define UTILS_SEMAPHORE_H_

#include <semaphore.h>

#include <cerrno>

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

    // A signal delivered to the blocked thread returns EINTR without consuming a
    // unit, so the wait has to be resumed rather than treated as an acquisition.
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

#endif  // UTILS_SEMAPHORE_H_
