/**
 * engine.cpp
 * INE5424
 *
 * Copyright (c) 2026. All rights reserved.
 */

#include "lib/include/engine.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <linux/if_packet.h>
#include <net/if.h>
#include <sched.h>
#include <semaphore.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <stdexcept>

#include "lib/include/utils/traits.h"

namespace {

// A sentinel the creator writes last, so an opener that mapped the segment mid
// setup spins until it is fully initialised. Not a tunable, so it stays here.
constexpr unsigned int BUS_READY = 0x50325342;

// The receive thread and the SIGIO handler wake through this. It lives in the
// shared segment so a sibling process can post it too; sem_post is the only
// primitive signal-safety(7) lets the handler call.
sem_t *arrival = nullptr;

void sem_wait_uninterrupted(sem_t *semaphore) {
    while (sem_wait(semaphore) == -1 && errno == EINTR) {
    }
}

}  // namespace

// One bounded ring per consumer process: the classic producer/consumer buffer
// guarded by free/used/lock semaphores. A sender produces into every other live
// participant's ring; each process consumes only its own.
struct Engine::Local_Bus {
    static const unsigned int PARTICIPANTS = Traits<Engine>::LOCAL_PARTICIPANTS;
    static const unsigned int CAPACITY = Traits<Engine>::LOCAL_CAPACITY;

    struct Slot {
        unsigned int size;
        unsigned char frame[sizeof(Ethernet::Frame)];
    };

    struct Mailbox {
        pid_t owner;
        sem_t event;
        sem_t free;
        sem_t used;
        sem_t lock;
        unsigned int head;
        unsigned int tail;
        Slot ring[CAPACITY];
    };

    unsigned int ready;
    sem_t registry;
    Mailbox mailbox[PARTICIPANTS];
};

Engine::Engine() : _socket(-1), _ifindex(0), _shm(-1), _bus(nullptr), _slot(0) {
    // Bound to our own ethertype, so the kernel drops everything else, the
    // guest's own IPv6 included, before waking this process.
    _socket = socket(AF_PACKET, SOCK_RAW, htons(Traits<Engine>::PROTOCOL));
    if (_socket == -1) {
        throw std::runtime_error("failed to create the raw socket");
    }

    _ifindex = if_nametoindex(Traits<Engine>::INTERFACE);
    if (_ifindex == 0) {
        throw std::runtime_error("interface not found");
    }

    sockaddr_ll address = {};
    address.sll_family = AF_PACKET;
    address.sll_protocol = htons(Traits<Engine>::PROTOCOL);
    address.sll_ifindex = _ifindex;
    if (bind(_socket, reinterpret_cast<sockaddr *>(&address), sizeof(address)) < 0) {
        throw std::runtime_error("failed to bind the socket to the interface");
    }

    ifreq request = {};
    std::strncpy(request.ifr_name, Traits<Engine>::INTERFACE, IFNAMSIZ - 1);
    if (ioctl(_socket, SIOCGIFHWADDR, &request) < 0) {
        throw std::runtime_error("failed to read the interface address");
    }
    _address = Ethernet::Address(
            reinterpret_cast<const unsigned char *>(request.ifr_hwaddr.sa_data));

    open_local_bus();

    struct sigaction action = {};
    action.sa_handler = &Engine::handle_sigio;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;
    if (sigaction(SIGIO, &action, nullptr) < 0) {
        throw std::runtime_error("failed to install the SIGIO handler");
    }

    // Only now, with the handler installed. Until then SIGIO would terminate the
    // process, and a peer already talking on the bus can trigger one at any moment.
    int flags = fcntl(_socket, F_GETFL);
    if (flags < 0 || fcntl(_socket, F_SETOWN, getpid()) < 0 ||
        fcntl(_socket, F_SETFL, flags | O_ASYNC) < 0) {
        throw std::runtime_error("failed to enable asynchronous notification");
    }
}

Engine::~Engine() {
    // Drop O_ASYNC first, then ignore SIGIO: F_SETOWN aimed the signal at the
    // process, so a pending one can still land inside this destructor.
    int flags = fcntl(_socket, F_GETFL);
    if (flags != -1) {
        fcntl(_socket, F_SETFL, flags & ~O_ASYNC);
    }
    struct sigaction ignore = {};
    ignore.sa_handler = SIG_IGN;
    sigemptyset(&ignore.sa_mask);
    sigaction(SIGIO, &ignore, nullptr);

    close_local_bus();

    close(_socket);
}

const Ethernet::Address &Engine::address() const {
    return _address;
}

int Engine::send(const void *frame, unsigned int size) {
    produce_local(frame, size);

    const Ethernet::Header *header = static_cast<const Ethernet::Header *>(frame);

    sockaddr_ll destination = {};
    destination.sll_family = AF_PACKET;
    destination.sll_ifindex = _ifindex;
    destination.sll_halen = Ethernet::ADDRESS_SIZE;
    std::memcpy(destination.sll_addr, header->dst.bytes(), Ethernet::ADDRESS_SIZE);

    return sendto(_socket, frame, size, 0, reinterpret_cast<sockaddr *>(&destination),
                  sizeof(destination));
}

int Engine::receive(void *frame, unsigned int size) {
    int local = consume_local(frame, size);
    if (local > 0) {
        return local;
    }

    for (;;) {
        int received = recvfrom(_socket, frame, size, MSG_DONTWAIT, nullptr, nullptr);
        if (received == -1) {
            // An empty socket is how a drain normally ends; anything else is a
            // fault, and the layer above treats the two differently. EINTR
            // cannot happen: the read never blocks, so there is nothing to
            // interrupt.
            return (errno == EAGAIN || errno == EWOULDBLOCK) ? 0 : -1;
        }
        // A frame from our own MAC is either QEMU's echo of our broadcast or a
        // sibling's local frame we already took from shared memory.
        if (static_cast<const Ethernet::Header *>(frame)->src == _address) {
            continue;
        }
        return received;
    }
}

void Engine::wait_event() {
    if (arrival != nullptr) {
        sem_wait_uninterrupted(arrival);
    }
}

void Engine::signal_event() {
    if (arrival != nullptr) {
        sem_post(arrival);
    }
}

void Engine::handle_sigio(int) {
    // A handler has to leave errno as it found it: the interrupted code may sit
    // between a failed syscall and the test of errno.
    int saved = errno;
    if (arrival != nullptr) {
        sem_post(arrival);
    }
    errno = saved;
}

int Engine::produce_local(const void *frame, unsigned int size) {
    if (_bus == nullptr || size < sizeof(Ethernet::Header) || size > sizeof(Ethernet::Frame)) {
        return 0;
    }

    // Siblings share this VM's MAC, so a unicast frame addressed to another
    // vehicle must not land in any of their mailboxes.
    const Ethernet::Header *header = static_cast<const Ethernet::Header *>(frame);
    if (header->dst != Ethernet::Address::BROADCAST && header->dst != _address) {
        return 0;
    }

    pid_t self = getpid();
    for (unsigned int i = 0; i < Local_Bus::PARTICIPANTS; ++i) {
        Local_Bus::Mailbox &box = _bus->mailbox[i];
        if (box.owner == 0 || box.owner == self) {
            continue;
        }
        if (sem_trywait(&box.free) != 0) {
            continue;  // consumer is not keeping up; drop, as a lossy link would
        }
        sem_wait_uninterrupted(&box.lock);
        Local_Bus::Slot &slot = box.ring[box.tail];
        slot.size = size;
        std::memcpy(slot.frame, frame, size);
        box.tail = (box.tail + 1) % Local_Bus::CAPACITY;
        sem_post(&box.lock);
        sem_post(&box.used);
        sem_post(&box.event);
    }
    return 0;
}

int Engine::consume_local(void *frame, unsigned int size) {
    if (_bus == nullptr) {
        return 0;
    }

    Local_Bus::Mailbox &box = _bus->mailbox[_slot];
    if (sem_trywait(&box.used) != 0) {
        return 0;  // empty, not an error
    }
    sem_wait_uninterrupted(&box.lock);
    Local_Bus::Slot &slot = box.ring[box.head];
    unsigned int length = slot.size;
    if (length > size) {
        length = size;
    }
    std::memcpy(frame, slot.frame, length);
    box.head = (box.head + 1) % Local_Bus::CAPACITY;
    sem_post(&box.lock);
    sem_post(&box.free);
    return static_cast<int>(length);
}

void Engine::open_local_bus() {
    bool creator = false;
    _shm = shmget(Traits<Engine>::LOCAL_KEY, sizeof(Local_Bus), IPC_CREAT | IPC_EXCL | 0600);
    if (_shm >= 0) {
        creator = true;
    } else if (errno == EEXIST) {
        _shm = shmget(Traits<Engine>::LOCAL_KEY, sizeof(Local_Bus), 0600);
    }
    if (_shm < 0) {
        throw std::runtime_error("failed to open the local bus");
    }

    void *attached = shmat(_shm, nullptr, 0);
    if (attached == reinterpret_cast<void *>(-1)) {
        throw std::runtime_error("failed to attach the local bus");
    }
    _bus = static_cast<Local_Bus *>(attached);

    if (creator) {
        for (unsigned int i = 0; i < Local_Bus::PARTICIPANTS; ++i) {
            Local_Bus::Mailbox &box = _bus->mailbox[i];
            box.owner = 0;
            box.head = 0;
            box.tail = 0;
            sem_init(&box.event, 1, 0);
            sem_init(&box.free, 1, Local_Bus::CAPACITY);
            sem_init(&box.used, 1, 0);
            sem_init(&box.lock, 1, 1);
        }
        sem_init(&_bus->registry, 1, 1);
        _bus->ready = BUS_READY;  // published last: openers spin until they see it
    } else {
        while (_bus->ready != BUS_READY) {
            sched_yield();
        }
    }

    sem_wait_uninterrupted(&_bus->registry);
    _slot = Local_Bus::PARTICIPANTS;
    for (unsigned int i = 0; i < Local_Bus::PARTICIPANTS; ++i) {
        pid_t owner = _bus->mailbox[i].owner;
        if (owner != 0 && kill(owner, 0) == -1 && errno == ESRCH) {
            _bus->mailbox[i].owner = 0;  // reclaim a crashed participant's slot
        }
        if (_slot == Local_Bus::PARTICIPANTS && _bus->mailbox[i].owner == 0) {
            _slot = i;
        }
    }
    if (_slot == Local_Bus::PARTICIPANTS) {
        sem_post(&_bus->registry);
        throw std::runtime_error("local bus is full");
    }

    // Nobody produces into an unowned mailbox, so its ring is reset here, before
    // it is claimed, in case its previous owner crashed mid-buffer.
    Local_Bus::Mailbox &box = _bus->mailbox[_slot];
    sem_destroy(&box.event);
    sem_destroy(&box.free);
    sem_destroy(&box.used);
    sem_init(&box.event, 1, 0);
    sem_init(&box.free, 1, Local_Bus::CAPACITY);
    sem_init(&box.used, 1, 0);
    box.head = 0;
    box.tail = 0;
    box.owner = getpid();
    arrival = &box.event;
    sem_post(&_bus->registry);
}

void Engine::close_local_bus() {
    if (_bus == nullptr) {
        return;
    }

    arrival = nullptr;
    sem_wait_uninterrupted(&_bus->registry);
    if (_slot < Local_Bus::PARTICIPANTS && _bus->mailbox[_slot].owner == getpid()) {
        _bus->mailbox[_slot].owner = 0;
    }
    bool last = true;
    for (unsigned int i = 0; i < Local_Bus::PARTICIPANTS; ++i) {
        if (_bus->mailbox[i].owner != 0) {
            last = false;
            break;
        }
    }
    sem_post(&_bus->registry);

    shmdt(_bus);
    _bus = nullptr;
    if (last) {
        shmctl(_shm, IPC_RMID, nullptr);
    }
    _shm = -1;
}
