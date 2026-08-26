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
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <stdexcept>

#include "lib/include/utils/traits.h"

static_assert(std::atomic<Engine *>::is_always_lock_free,
              "the SIGIO handler reads this pointer, so it cannot take a lock");

std::atomic<Engine *> Engine::_instance{nullptr};

Engine::Engine() : _socket(-1), _ifindex(0), _event(0) {
    // Bound to our own ethertype, so the kernel drops everything else, the
    // guest's own IPv6 included, before waking this process.
    _socket = socket(AF_PACKET, SOCK_RAW, htons(Traits<Engine>::PROTOCOL));
    if (_socket == -1) {
        throw std::runtime_error("failed to create the raw socket");
    }

    try {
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

        struct sigaction action = {};
        action.sa_handler = &Engine::handle_sigio;
        sigemptyset(&action.sa_mask);
        action.sa_flags = SA_RESTART;
        if (sigaction(SIGIO, &action, nullptr) < 0) {
            throw std::runtime_error("failed to install the SIGIO handler");
        }

        // One engine per process: the handler has a single process-wide
        // semaphore to hand the frame over to. Stage 2 brings a second
        // transport, and with it a table indexed by descriptor.
        Engine *unclaimed = nullptr;
        if (!_instance.compare_exchange_strong(unclaimed, this)) {
            throw std::runtime_error("this process already has a socket engine");
        }

        // Only now, with the handler installed and the engine reachable from
        // it. Until then SIGIO would terminate the process, and a peer already
        // talking on the bus can trigger one at any moment.
        int flags = fcntl(_socket, F_GETFL);
        if (flags < 0 || fcntl(_socket, F_SETOWN, getpid()) < 0 ||
            fcntl(_socket, F_SETFL, flags | O_ASYNC) < 0) {
            _instance.store(nullptr);
            throw std::runtime_error("failed to enable asynchronous notification");
        }
    } catch (...) {
        close(_socket);
        throw;
    }
}

Engine::~Engine() {
    // Disarm before the semaphore the handler posts to disappears: drop
    // O_ASYNC first, then ignore SIGIO. F_SETOWN aimed the signal at the
    // process, so a pending one can still land inside this destructor. The order
    // below keeps that harmless: until SIG_IGN takes hold the handler still
    // finds _instance pointing here, and _event outlives this body because
    // members are destroyed only after it returns.
    int flags = fcntl(_socket, F_GETFL);
    if (flags != -1) {
        fcntl(_socket, F_SETFL, flags & ~O_ASYNC);
    }
    struct sigaction ignore = {};
    ignore.sa_handler = SIG_IGN;
    sigemptyset(&ignore.sa_mask);
    sigaction(SIGIO, &ignore, nullptr);

    _instance.store(nullptr);
    close(_socket);
}

const Ethernet::Address &Engine::address() const {
    return _address;
}

int Engine::send(const void *frame, unsigned int size) {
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
    for (;;) {
        int received = recvfrom(_socket, frame, size, MSG_DONTWAIT, nullptr, nullptr);
        if (received == -1) {
            // An empty socket is how a drain normally ends; anything else is a
            // fault, and the layer above treats the two differently. EINTR
            // cannot happen: the read never blocks, so there is nothing to
            // interrupt.
            return (errno == EAGAIN || errno == EWOULDBLOCK) ? 0 : -1;
        }
        if (static_cast<unsigned int>(received) < sizeof(Ethernet::Header)) {
            continue;
        }
        // QEMU's multicast bus echoes a broadcast back to whoever sent it, as
        // an ordinary incoming frame that no kernel flag sets apart.
        if (static_cast<const Ethernet::Header *>(frame)->src == _address) {
            continue;
        }
        return received;
    }
}

void Engine::wait_event() {
    _event.p();
}

void Engine::signal_event() {
    _event.v();
}

void Engine::handle_sigio(int) {
    // A handler has to leave errno as it found it: the code it interrupted may
    // be sitting between a failed syscall and the test of errno.
    int saved = errno;
    Engine *engine = _instance.load();
    if (engine != nullptr) {
        engine->signal_event();
    }
    errno = saved;
}
