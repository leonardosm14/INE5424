/**
 * position.h
 * INE5424
 *
 * A point of the 1000 m grid, in metres. Its quadrant is the collision domain.
 *
 *   q1: x 0..499,  y 0..499     q2: x 500..999, y 0..499
 *   q4: x 0..499,  y 500..999   q3: x 500..999, y 500..999
 */

#ifndef POSITION_H_
#define POSITION_H_

#include "kernel/kernell_gps.h"

class Position {
 public:
    static const short GRID = KERNELL_GPS_GRID;
    static const short NO_QUADRANT = 0;

    // Off the grid: the central RSU, which is in no quadrant.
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

    short quadrant() const {
        if (!on_grid()) {
            return NO_QUADRANT;
        }
        bool left = _x < GRID / 2;
        bool top = _y < GRID / 2;
        if (top) {
            return left ? 1 : 2;
        }
        return left ? 4 : 3;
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
