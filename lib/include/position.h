/**
 * position.h
 * INE5424
 *
 * A point of the simulated grid, in metres, as the GPS driver reports it and as
 * every frame carries it. The quadrant is derived from it, here and nowhere
 * else, so the collision domain a frame belongs to always follows from where its
 * sender was.
 *
 *   q1: x 0..499,  y 0..499     q2: x 500..999, y 0..499
 *   q4: x 0..499,  y 500..999   q3: x 500..999, y 500..999
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef POSITION_H_
#define POSITION_H_

#include "kernel/kernell_gps.h"

class Position {
 public:
    static const short GRID = KERNELL_GPS_GRID;
    static const short NO_QUADRANT = 0;

    // Off the grid: where a machine that is in no quadrant, the central RSU,
    // says it is, so no quadrant filters what it sends.
    Position() : _x(-1), _y(-1) {
    }
    Position(short x, short y) : _x(x), _y(y) {
    }

    short x() const {
        return _x;
    }
    short y() const {
        return _y;
    }

    bool on_grid() const {
        return _x >= 0 && _x < GRID && _y >= 0 && _y < GRID;
    }

    // 1 to 4, or NO_QUADRANT for a position off the grid.
    short quadrant() const {
        if (!on_grid()) {
            return NO_QUADRANT;
        }
        if (_x < GRID / 2) {
            if (_y < GRID / 2) {
                return 1;
            }
            return 4;
        }
        if (_y < GRID / 2) {
            return 2;
        }
        return 3;
    }

    bool operator==(const Position &other) const {
        return _x == other._x && _y == other._y;
    }
    bool operator!=(const Position &other) const {
        return !(*this == other);
    }

 private:
    short _x;
    short _y;
};

#endif  // POSITION_H_
