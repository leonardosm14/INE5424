/**
 * gps-test.cpp
 * INE5424
 *
 * The GPS driver, inside a real VM, through the library's GPS: the image boots
 * this program instead of the vehicle. It samples the position for four
 * seconds, prints one GPS line the script reads and powers the machine off. The
 * driver answers a point of the grid, and the quadrant is worked out from it
 * here, by the library. Whether the position has to move or stay put is the
 * script's to judge, since it is the one that boots the machine with or without
 * a fixed quadrant.
 *
 * A vehicle starts from rest and accelerates at a constant rate for at least
 * the first six seconds of its trip, so the distance it covers goes as t^2: it
 * has to travel further in the second half of the window than in the first.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#include <sys/reboot.h>
#include <time.h>
#include <unistd.h>

#include <cmath>
#include <cstdio>
#include <exception>

#include "lib/include/gps.h"

namespace {

// The fastest the driver can go: sqrt(5 m/s^2 * 1415 m), the longest trip at the
// strongest acceleration. A step between two samples is never longer than this
// for the time that really passed between them.
const double MAX_SPEED = 85.0;
const unsigned int SAMPLES = 40;
const long PAUSE_NS = 100 * 1000 * 1000;

double seconds() {
    timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec + now.tv_nsec / 1e9;
}

double distance(const Position &from, const Position &to) {
    return std::hypot(to.x() - from.x(), to.y() - from.y());
}

}  // namespace

int main() {
    bool on_grid = false;
    bool constant = false;
    bool smooth = false;
    bool accelerating = false;
    unsigned int moves = 0;
    Position first;
    try {
        on_grid = true;
        constant = true;
        smooth = true;
        Position previous;
        Position middle;
        Position last;
        double start = 0;
        double before = 0;
        bool halfway = false;
        for (unsigned int i = 0; i < SAMPLES; ++i) {
            Position position = GPS::position();
            double now = seconds();
            if (i == 0) {
                first = position;
                start = now;
            } else {
                if (position != previous) {
                    ++moves;
                }
                // Two metres of slack for the rounding to whole metres.
                smooth &= distance(previous, position) <= MAX_SPEED * (now - before) + 2;
            }
            if (!halfway && now - start >= 2.0) {
                middle = position;
                halfway = true;
            }
            on_grid &= position.on_grid();
            constant &= position == first;
            previous = position;
            last = position;
            before = now;
            timespec pause = {0, PAUSE_NS};
            nanosleep(&pause, nullptr);
        }
        accelerating = halfway && distance(middle, last) > distance(first, middle);
    } catch (const std::exception &error) {
        std::printf("GPS error: %s\n", error.what());
        on_grid = false;
    }
    std::printf("GPS x=%d y=%d quadrant=%d on_grid=%d constant=%d moved=%d smooth=%d "
                "accelerating=%d\n",
                first.x(), first.y(), first.quadrant(), on_grid, constant, moves > 0, smooth,
                accelerating);
    std::fflush(stdout);
    reboot(RB_POWER_OFF);
    return 0;
}
