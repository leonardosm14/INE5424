/**
 * local_bus.h
 * INE5424
 *
 * The shared-memory medium between the processes of one vehicle. Every process
 * that joins gets a mailbox: a bounded ring guarded the way Dijkstra's
 * producer/consumer is, with `free` counting empty slots, `used` counting full
 * ones and `lock` around the ring's head and tail. A sender writes into the
 * mailbox of every other member and reads only its own.
 *
 * The components reach it through Shared_Engine, and the vehicle's gateway joins
 * it too, to carry frames between it and the wire.
 *
 * Copyright (c) 2026. All rights reserved.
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

    // Joins the bus of this key, creating it if nobody holds it yet.
    explicit Local_Bus(key_t key) {
        // Creating the System V semaphore is the atomic step: exactly one
        // process gets it with IPC_EXCL, and Linux starts it at 0 (semget(2)).
        // Everyone else blocks on it until the creator has built the segment and
        // lets them in, so no one ever reads a half-built bus.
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
            // A creator that fails keeps the registry held: letting the others
            // in would hand them a segment nobody built.
            if (!creator) {
                unlock_registry();
            }
            throw std::runtime_error("failed to map the local bus");
        }
        // Nothing in Shared is a pointer, because every process maps the
        // segment at an address of its own.
        _shared = creator ? new (memory) Shared : static_cast<Shared *>(memory);

        if (_shared->joined == MEMBERS) {
            unlock_registry();
            throw std::runtime_error("the local bus has no mailbox left");
        }
        // Mailboxes are never handed out twice, so none is ever reset, and no
        // semaphore is ever initialised a second time (sem_init(3): undefined).
        _slot = _shared->joined++;
        ++_shared->present;
        Mailbox &own = _shared->mailbox[_slot];
        own.lock.p();
        own.member = true;
        own.lock.v();
        unlock_registry();
    }

    ~Local_Bus() {
        Mailbox &own = _shared->mailbox[_slot];
        own.lock.p();
        own.member = false;
        own.lock.v();

        lock_registry();
        bool last = --_shared->present == 0;
        shmdt(_shared);
        if (last) {
            // Removed while still holding the registry, so a process that tries
            // to join right now fails loudly instead of landing on a bus that is
            // being torn down. The next one to come creates a fresh bus.
            shmctl(_segment, IPC_RMID, nullptr);
            semctl(_registry, 0, IPC_RMID);
        } else {
            unlock_registry();
        }
    }

    Local_Bus(const Local_Bus &) = delete;
    Local_Bus &operator=(const Local_Bus &) = delete;

    // Copies the frame into the mailbox of every other member. A sender never
    // waits on a reader, so a slow one cannot hold up the rest of the vehicle:
    // a full mailbox refuses the frame, and the call says so by returning false.
    bool produce(const void *frame, unsigned int size) {
        bool delivered = true;
        for (unsigned int i = 0; i < MEMBERS; ++i) {
            if (i == _slot) {
                continue;
            }
            Mailbox &box = _shared->mailbox[i];
            box.lock.p();
            if (!box.member) {
                box.lock.v();
                continue;
            }
            if (!box.free.try_p()) {
                box.lock.v();
                delivered = false;
                continue;
            }
            Slot &slot = box.ring[box.tail];
            slot.size = size;
            std::memcpy(slot.frame, frame, size);
            box.tail = (box.tail + 1) % CAPACITY;
            box.lock.v();
            box.used.v();
            box.arrival.v();
        }
        return delivered;
    }

    // The next frame from a sibling, or 0 when the mailbox is empty.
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

    // Posted once per frame left here. In the gateway the Engine's SIGIO
    // handler posts it too, so one wait covers both media.
    Semaphore &arrival() {
        return _shared->mailbox[_slot].arrival;
    }

    // The PTP offset the vehicle's clock carries, shared by every process that
    // maps the segment so they all read the same corrected time. The gateway's
    // PTP writes it; the components only read it. Guarded like the ring, since
    // it is read on the send path and written off the PTP exchange.
    long long clock_offset() {
        _shared->clock_lock.p();
        long long value = _shared->clock_offset;
        _shared->clock_lock.v();
        return value;
    }

    // Added to, never assigned, so a correction only nudges the clock and two
    // of them never lose one another.
    void adjust_clock(long long delta) {
        _shared->clock_lock.p();
        _shared->clock_offset += delta;
        _shared->clock_lock.v();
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
        Semaphore clock_lock{1, true};
        long long clock_offset = 0;
        Mailbox mailbox[MEMBERS];
    };

    // semop is not async-signal-safe, which is why the registry is the only
    // System V semaphore here: it is touched on joining and leaving, never on
    // the data path nor in the SIGIO handler. A caught signal does interrupt it,
    // and semop is never restarted, SA_RESTART or not (signal(7)): the vehicle's
    // process already has its gateway's SIGIO armed when its own stack joins.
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
