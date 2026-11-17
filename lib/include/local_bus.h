/**
 * local_bus.h
 * INE5424
 *
 * Shared memory between the processes of one vehicle. Each member owns a
 * mailbox, a bounded producer/consumer ring (free, used and lock semaphores);
 * a sender writes into every other member's mailbox and reads only its own.
 */

#ifndef LOCAL_BUS_H_
#define LOCAL_BUS_H_

#include <sys/ipc.h>
#include <sys/sem.h>
#include <sys/shm.h>

#include <cerrno>
#include <cstring>
#include <new>
#include <stdexcept>

#include "lib/include/ethernet.h"
#include "lib/include/utils/semaphore.h"
#include "lib/include/utils/traits.h"

class Local_Bus {
 public:
    static const unsigned int MEMBERS = Traits<Local_Bus>::MEMBERS;
    static const unsigned int CAPACITY = Traits<Local_Bus>::CAPACITY;

    // Joins the bus of this key, creating it if nobody holds it.
    explicit Local_Bus(key_t key) {
        // Whoever creates the System V semaphore builds the segment; it starts
        // at 0, so the others wait until the segment is ready.
        _registry = semget(key, 1, IPC_CREAT | IPC_EXCL | 0600);
        bool creator = _registry != -1;
        if (!creator) {
            _registry = semget(key, 1, 0600);
            if (_registry == -1) {
                throw std::runtime_error("failed to reach the local bus");
            }
            lock_registry();
        }

        _segment = shmget(key, sizeof(Shared), IPC_CREAT | 0600);
        void *memory = shmat(_segment, nullptr, 0);
        if (memory == reinterpret_cast<void *>(-1)) {
            if (!creator) {
                unlock_registry();
            }
            throw std::runtime_error("failed to map the local bus");
        }
        _shared = creator ? new (memory) Shared : static_cast<Shared *>(memory);

        if (_shared->joined == MEMBERS) {
            unlock_registry();
            throw std::runtime_error("the local bus is full");
        }
        // Mailboxes are never reused, so no semaphore is initialised twice.
        _slot = _shared->joined++;
        ++_shared->present;
        set_member(true);
        unlock_registry();
    }

    ~Local_Bus() {
        set_member(false);
        lock_registry();
        bool last = --_shared->present == 0;
        shmdt(_shared);
        if (last) {
            shmctl(_segment, IPC_RMID, nullptr);
            semctl(_registry, 0, IPC_RMID);
        } else {
            unlock_registry();
        }
    }

    Local_Bus(const Local_Bus &) = delete;
    Local_Bus &operator=(const Local_Bus &) = delete;

    // Never blocks on a reader: a full mailbox refuses the frame and the call
    // returns false.
    bool produce(const void *frame, unsigned int size) {
        bool delivered = true;
        for (unsigned int i = 0; i < MEMBERS; ++i) {
            Mailbox &box = _shared->mailbox[i];
            if (i == _slot) {
                continue;
            }
            box.lock.p();
            if (box.member && box.free.try_p()) {
                Slot &slot = box.ring[box.tail];
                slot.size = size;
                std::memcpy(slot.frame, frame, size);
                box.tail = (box.tail + 1) % CAPACITY;
                box.used.v();
                box.arrival.v();
            } else if (box.member) {
                delivered = false;
            }
            box.lock.v();
        }
        return delivered;
    }

    // Size of the next frame, 0 when the mailbox is empty.
    int consume(void *frame) {
        Mailbox &own = _shared->mailbox[_slot];
        if (!own.used.try_p()) {
            return 0;
        }
        own.lock.p();
        Slot &slot = own.ring[own.head];
        unsigned int size = slot.size;
        std::memcpy(frame, slot.frame, size);
        own.head = (own.head + 1) % CAPACITY;
        own.lock.v();
        own.free.v();
        return static_cast<int>(size);
    }

    Semaphore &arrival() {
        return _shared->mailbox[_slot].arrival;
    }

    // Every waiter passes the post on, so one post releases them all.
    void wait_synchronized() {
        _shared->synchronized.p();
        _shared->synchronized.v();
    }

    void synchronized() {
        _shared->synchronized.v();
    }

    // The quadrant's key, shared by every process of the vehicle.
    unsigned long long key() {
        _shared->key_lock.p();
        unsigned long long key = _shared->key;
        _shared->key_lock.v();
        return key;
    }

    void key(unsigned long long key) {
        _shared->key_lock.p();
        _shared->key = key;
        _shared->key_lock.v();
    }

 private:
    struct Slot {
        unsigned int size;
        unsigned char frame[sizeof(Ethernet::Frame)];
    };

    struct Mailbox {
        bool member = false;
        Semaphore arrival{0, true};
        Semaphore free{CAPACITY, true};
        Semaphore used{0, true};
        Semaphore lock{1, true};
        unsigned int head = 0;
        unsigned int tail = 0;
        Slot ring[CAPACITY];
    };

    struct Shared {
        unsigned int joined = 0;
        unsigned int present = 0;
        Semaphore synchronized{0, true};
        Semaphore key_lock{1, true};
        unsigned long long key = 0;
        Mailbox mailbox[MEMBERS];
    };

    void set_member(bool member) {
        Mailbox &own = _shared->mailbox[_slot];
        own.lock.p();
        own.member = member;
        own.lock.v();
    }

    // semop is never restarted after a signal, and the gateway catches SIGIO.
    void lock_registry() {
        sembuf down = {0, -1, 0};
        while (semop(_registry, &down, 1) == -1) {
            if (errno != EINTR) {
                throw std::runtime_error("the local bus was removed while joining it");
            }
        }
    }

    void unlock_registry() {
        sembuf up = {0, 1, 0};
        semop(_registry, &up, 1);
    }

    int _registry;
    int _segment;
    Shared *_shared;
    unsigned int _slot;
};

#endif  // LOCAL_BUS_H_
