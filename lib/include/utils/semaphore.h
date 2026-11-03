/**
 * semaphore.h
 * INE5424
 *
 * Counting semaphore over sem_t; v() is sem_post, so a signal handler may call it.
 */

#ifndef UTILS_SEMAPHORE_H_
#define UTILS_SEMAPHORE_H_

#include <semaphore.h>
#include <time.h>

#include <cerrno>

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

    void p() {
        while (sem_wait(&_semaphore) == -1 && errno == EINTR) {
        }
    }

    bool try_p() {
        return sem_trywait(&_semaphore) == 0;
    }

    // False when the time ran out.
    bool timed_p(unsigned int milliseconds) {
        timespec limit;
        clock_gettime(CLOCK_REALTIME, &limit);
        limit.tv_sec += milliseconds / 1000;
        limit.tv_nsec += static_cast<long>(milliseconds % 1000) * 1000000L;
        if (limit.tv_nsec >= 1000000000L) {
            limit.tv_nsec -= 1000000000L;
            ++limit.tv_sec;
        }
        while (sem_timedwait(&_semaphore, &limit) == -1) {
            if (errno != EINTR) {
                return false;
            }
        }
        return true;
    }

    void v() {
        sem_post(&_semaphore);
    }

 private:
    sem_t _semaphore;
};

#endif  // UTILS_SEMAPHORE_H_
