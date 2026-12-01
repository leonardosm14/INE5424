/**
 * trace.h
 * INE5424
 */

#ifndef TRACE_H_
#define TRACE_H_

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "lib/include/gps.h"
#include "lib/include/position.h"
#include "lib/include/stack.h"

class Trace {
 public:
    static constexpr int OFFSET = 310;                 // m, the map's middle (190) to the grid's (500)
    static constexpr unsigned int STEP_MS = 100;       // the simulation's period

    // Throws if the file is missing or has no row.
    explicit Trace(const std::string &path) {
        std::ifstream in(path);
        if (!in) {
            throw std::runtime_error("cannot open the trace " + path);
        }
        std::string line;
        std::getline(in, line);
        int x = column(line, "x");
        int y = column(line, "y");
        while (std::getline(in, line)) {
            std::vector<std::string> field = split(line);
            if (field.size() > static_cast<std::size_t>(std::max(x, y))) {
                _points.push_back(on_grid(std::stod(field[x]), std::stod(field[y])));
            }
        }
        if (_points.empty()) {
            throw std::runtime_error("the trace " + path + " has no row");
        }
    }

    std::size_t size() const {
        return _points.size();
    }

    // The recorded position at row `step`; the last one once the trace is over.
    Position at(std::size_t step) const {
        return _points[std::min(step, _points.size() - 1)];
    }

 private:
    static Position on_grid(double x, double y) {
        auto cell = [](double metres) {
            long value = std::lround(metres) + OFFSET;
            return static_cast<short>(std::min<long>(std::max<long>(value, 0), Position::GRID - 1));
        };
        return Position(cell(x), cell(y));
    }

    static std::vector<std::string> split(const std::string &line) {
        std::vector<std::string> fields;
        std::stringstream stream(line);
        std::string field;
        while (std::getline(stream, field, ',')) {
            fields.push_back(field);
        }
        return fields;
    }

    static int column(const std::string &header, const std::string &name) {
        std::vector<std::string> names = split(header);
        for (std::size_t i = 0; i < names.size(); ++i) {
            if (names[i] == name || names[i] == name + "\r") {
                return static_cast<int>(i);
            }
        }
        throw std::runtime_error("the trace has no column " + name);
    }

    std::vector<Position> _points;
};

// Puts the VM where the trace was, a row every STEP_MS, on its own thread. For
// each row it logs what the GPS then answers and when, on the synchronised clock:
//
//   POS vm=N row=R t_ns=T x=X y=Y
//
// tests/compare-traces.cpp turns those into a CSV and compares it with the
// dataset's. It also says in the log every time a row takes the vehicle into
// another quadrant.
class Replay {
 public:
    Replay(unsigned int vehicle, const Trace &trace) : _vehicle(vehicle), _trace(trace) {
        // The first row is in place before anything reads the GPS.
        GPS::place(_trace.at(0));
    }

    ~Replay() {
        stop();
    }

    Replay(const Replay &) = delete;
    Replay &operator=(const Replay &) = delete;

    void start() {
        _thread = std::thread(&Replay::run, this);
    }

    void stop() {
        _stop.v();
        if (_thread.joinable()) {
            _thread.join();
        }
    }

    // After stop(): the thread that counts them is gone.
    unsigned int crossings() const {
        return _crossings;
    }

 private:
    void run() {
        typedef std::chrono::steady_clock Clock;
        const Clock::time_point begin = Clock::now();
        short quadrant = _trace.at(0).quadrant();
        log(0);
        for (std::size_t step = 1; step < _trace.size(); ++step) {
            // Up to the row's time counted from the start, so a late wake-up does not
            // push the rest back; stop() ends the wait at once.
            long long left = std::chrono::ceil<std::chrono::milliseconds>(
                                 begin + std::chrono::milliseconds(step * Trace::STEP_MS) - Clock::now())
                                 .count();
            bool stopped = left > 0 ? _stop.timed_p(static_cast<unsigned int>(left)) : _stop.try_p();
            if (stopped) {
                return;
            }
            Position here = _trace.at(step);
            GPS::place(here);
            log(step);
            if (here.quadrant() != quadrant) {
                std::printf("TRACE vm=%u t_ms=%zu x=%d y=%d quad %d -> %d\n", _vehicle,
                            step * Trace::STEP_MS, here.x(), here.y(), quadrant, here.quadrant());
                quadrant = here.quadrant();
                ++_crossings;
            }
        }
    }

    // What the library sees: the GPS read back, not the trace's row.
    void log(std::size_t step) {
        Position seen = GPS::position();
        std::printf("POS vm=%u row=%zu t_ns=%lld x=%d y=%d\n", _vehicle, step, Agent::now(),
                    seen.x(), seen.y());
    }

    const unsigned int _vehicle;
    const Trace &_trace;
    Semaphore _stop{0};
    unsigned int _crossings = 0;
    std::thread _thread;
};

#endif  // TRACE_H_
