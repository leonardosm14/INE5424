/**
 * shared_engine.cpp
 * INE5424
 *
 * Copyright (c) 2026. All rights reserved.
 */

#include "lib/include/shared_engine.h"

#include <cstdio>
#include <stdexcept>
#include <string>

namespace {

// Read from sysfs, which needs no socket: a component never opens one.
Ethernet::Address interface_address() {
    std::string path = std::string("/sys/class/net/") + Traits<Engine>::INTERFACE + "/address";
    std::FILE *file = std::fopen(path.c_str(), "r");
    if (file == nullptr) {
        throw std::runtime_error("interface not found");
    }
    unsigned int byte[Ethernet::ADDRESS_SIZE];
    int read = std::fscanf(file, "%x:%x:%x:%x:%x:%x", &byte[0], &byte[1], &byte[2], &byte[3],
                           &byte[4], &byte[5]);
    std::fclose(file);
    if (read != static_cast<int>(Ethernet::ADDRESS_SIZE)) {
        throw std::runtime_error("failed to read the interface address");
    }
    unsigned char mac[Ethernet::ADDRESS_SIZE];
    for (unsigned int i = 0; i < Ethernet::ADDRESS_SIZE; ++i) {
        mac[i] = static_cast<unsigned char>(byte[i]);
    }
    return Ethernet::Address(mac);
}

}  // namespace

Shared_Engine::Shared_Engine() : Shared_Engine(Traits<Local_Bus>::KEY, interface_address()) {
}
