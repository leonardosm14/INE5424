/**
 * vehicle.h
 * INE5424 - P1 (Stage 1)
 *
 * The vehicle: one QEMU VM, and the process that forks one child per component.
 * The fork happens before any component builds its stack, so each of them opens
 * its own socket instead of sharing a file description and stealing frames from
 * its siblings.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef APP_VEHICLE_H_
#define APP_VEHICLE_H_

#include "app/component.h"

class Vehicle {
 public:
    Vehicle(unsigned int id, unsigned int messages) : _id(id), _messages(messages) {
    }

    int run();

 private:
    int run_component(unsigned int index);

    // The vehicle is an agent too, and it reaches the other vehicles through the
    // same end-point its components use. Returns how many of them it heard.
    unsigned int announce();

    unsigned int _id;
    unsigned int _messages;
};

#endif  // APP_VEHICLE_H_
