/**
 * vehicle.h
 * INE5424
 *
 * The vehicle: one QEMU VM, and the process that forks a child per component.
 * It then speaks for the vehicle on the network as its RCU, an agent like the
 * components on the same API. Its end-point holds the RCU's address, and that
 * is what makes the library open the raw socket in this process and in no
 * other: the components talk over shared memory, and the RCU's stack carries
 * their frames to and from the other vehicles.
 *
 * The RSU is the same program on its own machine: no components, only an
 * end-point on the RSU's address, whose stack keeps the reference clock.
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

    // Announces this vehicle to the others while its components run.
    void announce(Endpoint *endpoint);

    unsigned int _id;
    unsigned int _messages;
};

#endif  // APP_VEHICLE_H_
