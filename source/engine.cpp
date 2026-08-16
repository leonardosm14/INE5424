/**
 * engine.cpp
 * INE5424
 *
 * Copyright (c) 2026. All rights reserved.
 */

#include "include/engine.h"

#include <linux/if_packet.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cstring>
#include <stdexcept>

#include "include/defs.h"

Engine::Engine() {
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
}

Engine::~Engine() {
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

    int sent = sendto(_socket, frame, size, 0, (struct sockaddr *)&addr, sizeof(addr));
    if (sent == -1) {
        throw std::runtime_error("Failed to send frame.");
    }

    return sent;
}

int Engine::receive(void *buffer, unsigned int size) {
    int received = recvfrom(_socket, buffer, size, 0, nullptr, nullptr);
    if (received == -1) {
        throw std::runtime_error("Failed to receive frame.");
    }
    return received;
}
