/**
 * compare-traces.cpp
 * INE5424
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "app/trace.h"

namespace {

const unsigned int VEHICLES = 15;
const long long STEP_NS = Trace::STEP_MS * 1000000LL;
// The components run 20 s (SECONDS in app/vehicle.cpp).
// Fifteen VMs share one host, which may stall one for a few steps.
const long long MAX_STALL_NS = 5 * STEP_NS;
const std::size_t RUNNING_ROWS = 20 * 1000 / Trace::STEP_MS;

struct Row {
    long long t_ns;
    int x, y;
};

struct Heard {
    long long t_ns;
    unsigned int from;
    int x, y;
};

// The marker may sit anywhere in a line a kernel message interrupted.
const char *find(const std::string &line, const char *marker) {
    return std::strstr(line.c_str(), marker);
}

}  // namespace

int main(int argc, char **argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: compare-traces <dataset dir> <logs dir>\n");
        return 2;
    }
    const std::string dataset = argv[1];
    const std::string logs = argv[2];
    unsigned int failures = 0;
    auto fail = [&failures](const char *what, unsigned int vehicle) {
        std::fprintf(stderr, "compare: vm%u: %s\n", vehicle, what);
        ++failures;
    };

    std::vector<Trace> trace;
    std::vector<std::vector<Row>> position(VEHICLES + 1);
    std::vector<std::vector<Heard>> heard(VEHICLES + 1);
    for (unsigned int vm = 1; vm <= VEHICLES; ++vm) {
        trace.emplace_back(dataset + "/vehicle_" + std::to_string(vm - 1) + ".csv");
        std::ifstream log(logs + "/vm" + std::to_string(vm) + ".log");
        std::string line;
        while (std::getline(log, line)) {
            unsigned int id, from;
            unsigned long row;
            long long t;
            int x, y;
            if (const char *at = find(line, "POS vm=")) {
                if (std::sscanf(at, "POS vm=%u row=%lu t_ns=%lld x=%d y=%d", &id, &row, &t, &x,
                                &y) == 5 && id == vm && row == position[vm].size()) {
                    position[vm].push_back(Row{t, x, y});
                }
            } else if (const char *at = find(line, "RX vm=")) {
                if (std::sscanf(at, "RX vm=%u from=%u t_ns=%lld x=%d y=%d", &id, &from, &t, &x,
                                &y) == 5 && id == vm) {
                    heard[vm].push_back(Heard{t, from, x, y});
                }
            }
        }
    }

    unsigned long checked_rows = 0, checked_heard = 0;
    long long latest = 0;
    for (unsigned int vm = 1; vm <= VEHICLES; ++vm) {
        const Trace &mine = trace[vm - 1];
        const std::vector<Row> &rows = position[vm];
        if (rows.size() < 100) {
            fail("replayed less than ten seconds of its trace", vm);
        }
        std::ofstream out(logs + "/output-vehicle_" + std::to_string(vm - 1) + ".csv");
        out << "row,t_ns,x,y,expected_x,expected_y\n";
        for (std::size_t i = 0; i < rows.size(); ++i) {
            Position want = mine.at(i);
            out << i << ',' << rows[i].t_ns << ',' << rows[i].x << ',' << rows[i].y << ','
                << want.x() << ',' << want.y() << '\n';
            if (rows[i].x != want.x() || rows[i].y != want.y()) {
                fail("the GPS answered a position the dataset does not have", vm);
                break;
            }
            // Each row comes a step after the last, on the synchronised clock, for as
            // long as the components run. After that the VMs power off and the host,
            // with fifteen of them on it, may hold the replay for a few steps.
            if (i > 0 && i < RUNNING_ROWS) {
                long long late = rows[i].t_ns - rows[i - 1].t_ns - STEP_NS;
                latest = std::max(latest, late);
                if (late > MAX_STALL_NS || late < -STEP_NS) {
                    fail("a row of the trace came too far off its step", vm);
                    break;
                }
            }
            ++checked_rows;
        }

        std::ofstream in(logs + "/heard-vehicle_" + std::to_string(vm - 1) + ".csv");
        in << "t_ns,from,x,y,expected_x,expected_y\n";
        for (const Heard &h : heard[vm]) {
            if (h.from < 1 || h.from > VEHICLES || position[h.from].empty()) {
                continue;
            }
            // The sender's row at the time its library stamped on the message.
            const std::vector<Row> &theirs = position[h.from];
            std::size_t row = 0;
            while (row + 1 < theirs.size() && theirs[row + 1].t_ns <= h.t_ns) {
                ++row;
            }
            Position want = trace[h.from - 1].at(row);
            in << h.t_ns << ',' << h.from << ',' << h.x << ',' << h.y << ',' << want.x() << ','
               << want.y() << '\n';
            // A step either way: the stamp is read a little before or after the row is put.
            bool near = false;
            for (std::size_t r = row > 0 ? row - 1 : 0; r <= row + 1 && r < theirs.size(); ++r) {
                Position p = trace[h.from - 1].at(r);
                near |= p.x() == h.x && p.y() == h.y;
            }
            if (!near) {
                fail("a message carries a position the sender's trace was not at, in that time",
                     vm);
                break;
            }
            ++checked_heard;
        }
        if (heard[vm].empty()) {
            fail("heard nobody", vm);
        }
    }
    if (failures == 0) {
        std::printf("compare: %lu GPS readings equal the dataset's rows, %lu messages carry the "
                    "position the dataset has for their sender, no row more than %.1f ms late while running\n",
                    checked_rows, checked_heard, latest / 1e6);
    }
    return failures == 0 ? 0 : 1;
}
