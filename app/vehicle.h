/**
 * vehicle.h
 * INE5424
 *
 * The vehicle: one QEMU VM, and the process that forks a child per component.
 * It is also the vehicle's gateway, the only process holding the raw socket:
 * the components talk over shared memory, and the gateway carries their frames
 * to and from the other vehicles.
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

    // The vehicle is an agent as well, and reaches the others through the same
    // end-point its components use, from a process of its own. Returns how many
    // of them it heard.
    int run_announce();
    unsigned int announce();

    unsigned int _id;
    unsigned int _messages;
};

#endif  // APP_VEHICLE_H_
