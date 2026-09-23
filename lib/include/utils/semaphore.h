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

#ifndef UTILS_SEMAPHORE_H_
#define UTILS_SEMAPHORE_H_

#include <semaphore.h>

#include <cerrno>

// sem_init, sem_post and sem_destroy go unchecked. None of them can fail the
// way this project uses them: the counts stay in the tens, nowhere near
// SEM_VALUE_MAX, and every semaphore lives for the whole run.
//
// Most of these synchronise threads of one process, the NIC's receive thread
// against the application's, and are private to it. The ones in the local bus
// synchronise the processes of a vehicle, so they are created shared and live
// inside the shared segment, where every process that maps it reaches the same
// counter.
class Semaphore {
 public:
    explicit Semaphore(unsigned int value = 0, bool between_processes = false) {
        sem_init(&_semaphore, between_processes ? 1 : 0, value);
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

    // Takes a unit only if one is there, for a caller that must not block.
    bool try_p() {
        return sem_trywait(&_semaphore) == 0;
    }

    void v() {
        sem_post(&_semaphore);
    }

 private:
    sem_t _semaphore;
};

#endif  // UTILS_SEMAPHORE_H_
