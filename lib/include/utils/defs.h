/**
 * defs.h
 * INE5424
 *
 * Header file to create constant definitions across the project;
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef DEFS_H_
#define DEFS_H_

constexpr const char *ETH0_INTERFACE = "eth0";

// Ethertype used for messages between vehicle components.
constexpr unsigned short VEHICLE_PROTOCOL = 0x88B5;

// One POSIX process is forked per vehicle for each of these components.
constexpr const char *const COMPONENTS[] = {"sensor", "powertrain", "ecu"};

#endif  // DEFS_H_
