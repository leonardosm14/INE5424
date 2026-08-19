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
#include <net/ethernet.h>
#include <net/if.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <stdexcept>

#include "lib/include/utils/defs.h"

std::vector<Engine *> Engine::_instances;

Engine::Engine() : _callback(nullptr), _running(false) {
    sem_init(&_sem, 0, 0);

    // Creates raw socket on Ethernet layer
    _socket = socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL));
    if (_socket == -1) {
        throw std::runtime_error("Failed to create raw socket.");
    }

    // Resolves interface name to int
    _ifindex = if_nametoindex(ETH0_INTERFACE);
    if (_ifindex == 0) {
        throw std::runtime_error("Unknown interface.");
    }

    // Binds socket to interface
    struct sockaddr_ll addr = {};
    addr.sll_family = AF_PACKET;
    addr.sll_protocol = htons(ETH_P_ALL);
    addr.sll_ifindex = _ifindex;

    if (bind(_socket, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        throw std::runtime_error("Failed to bind socket to interface.");
    }

    // Reads MAC address
    struct ifreq ifr = {};
    std::strncpy(ifr.ifr_name, ETH0_INTERFACE, IFNAMSIZ - 1);

    if (ioctl(_socket, SIOCGIFHWADDR, &ifr) < 0) {
        throw std::runtime_error("Failed to get MAC address.");
    }
    std::memcpy(_mac_address, ifr.ifr_hwaddr.sa_data, 6);

    _instances.push_back(this);
}

Engine::~Engine() {
    _instances.erase(std::remove(_instances.begin(), _instances.end(), this), _instances.end());

    if (_running) {
        _running = false;
        sem_post(&_sem);  // wakes notify_loop so it can observe _running == false
        _notify_thread.join();
    }
    sem_destroy(&_sem);

    // Closes socket on destruction
    close(_socket);
}

const unsigned char *Engine::address() const {
    return _mac_address;
}

int Engine::send(const void *frame, unsigned int size) {
    struct sockaddr_ll addr = {};
    addr.sll_family = AF_PACKET;
    addr.sll_ifindex = _ifindex;
    addr.sll_halen = 6;

    std::memcpy(addr.sll_addr, frame, 6);

    int sent;
    do {
        sent = sendto(_socket, frame, size, 0, (struct sockaddr *)&addr, sizeof(addr));
    } while (sent == -1 && errno == EAGAIN);  // socket may be non-blocking once notify() is used

    if (sent == -1) {
        throw std::runtime_error("Failed to send frame.");
    }

    return sent;
}

int Engine::receive(void *buffer, unsigned int size) {
    while (true) {
        struct sockaddr_ll address = {};
        socklen_t address_size = sizeof(address);
        int received = recvfrom(_socket, buffer, size, 0,
                                reinterpret_cast<struct sockaddr *>(&address), &address_size);
        if (received == -1) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return -1;  // no frame currently available
            }
            throw std::runtime_error("Failed to receive frame.");
        }

        if (address.sll_pkttype == PACKET_OUTGOING) {
            continue;  // this VM's own transmission, not a peer frame
        }

        // QEMU's multicast bus loops broadcasts back to their own sender as an
        // incoming frame (not flagged PACKET_OUTGOING), so the source MAC must
        // also be checked to discard it.
        const unsigned char *src = static_cast<const unsigned char *>(buffer) + 6;
        if (static_cast<unsigned int>(received) >= 12 &&
            std::memcmp(src, _mac_address, 6) == 0) {
            continue;
        }

        return received;
    }
}

void Engine::notify(void (*callback)(void)) {
    _callback = callback;

    if (fcntl(_socket, F_SETOWN, getpid()) < 0) {
        throw std::runtime_error("Failed to set socket owner for async notification.");
    }

    int flags = fcntl(_socket, F_GETFL);
    if (flags < 0 || fcntl(_socket, F_SETFL, flags | O_ASYNC | O_NONBLOCK) < 0) {
        throw std::runtime_error("Failed to enable asynchronous I/O on socket.");
    }

    struct sigaction sa = {};
    sa.sa_handler = &Engine::handle_sigio;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    if (sigaction(SIGIO, &sa, nullptr) < 0) {
        throw std::runtime_error("Failed to install SIGIO handler.");
    }

    _running = true;
    _notify_thread = std::thread(&Engine::notify_loop, this);
}

void Engine::notify_loop() {
    while (_running) {
        sem_wait(&_sem);
        if (_running && _callback) {
            _callback();
        }
    }
}

void Engine::handle_sigio(int) {
    // Async-signal-safe: only posts a semaphore, never touches user code
    // directly. The actual work happens on each engine's notify_loop thread.
    for (Engine *engine : _instances) {
        if (engine->_running) {
            sem_post(&engine->_sem);
        }
    }
}
