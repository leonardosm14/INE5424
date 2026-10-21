/**
 * gps-test.cpp
 * INE5424
 *
 * The GPS driver, inside a real VM, through the library's GPS: the image boots
 * this program instead of the vehicle. It samples the quadrant for a second,
 * prints one GPS line the script reads and powers the machine off. Whether the
 * quadrant has to stay put is the script's to judge, since it is the one that
 * boots the machine with or without a fixed quadrant.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#include <sys/reboot.h>
#include <time.h>
#include <unistd.h>

#include <cstdio>
#include <exception>

#include "lib/include/gps.h"

int main() {
    const unsigned int SAMPLES = 5;
    bool in_range = false;
    bool constant = false;
    short first = 0;
    try {
        in_range = true;
        constant = true;
        for (unsigned int i = 0; i < SAMPLES; ++i) {
            short quadrant = GPS::quadrant();
            if (i == 0) {
                first = quadrant;
            }
            in_range &= quadrant >= 1 && quadrant <= 4;
            constant &= quadrant == first;
            timespec pause = {0, 200 * 1000 * 1000};
            nanosleep(&pause, nullptr);
        }
    } catch (const std::exception &error) {
        std::printf("GPS error: %s\n", error.what());
        in_range = false;
    }
    std::printf("GPS quadrant=%d in_range=%d constant=%d\n", first, in_range, constant);
    std::fflush(stdout);
    reboot(RB_POWER_OFF);
    return 0;
}
