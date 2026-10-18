/**
 * clock-test.cpp
 * INE5424
 *
 * The clock driver, inside a real VM, through the library's Clock: the image
 * boots this program instead of the vehicle. It checks the three things the
 * driver promises and then powers the machine off, printing one CLOCK line the
 * script reads.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#include <sys/reboot.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <exception>

#include "lib/include/clock.h"

namespace {

const long long SECOND = 1000000000LL;

// A backward correction, the kind PTP makes whenever this vehicle runs ahead of
// the master. The time handed out afterwards still has to move forward and
// never repeat, for the whole VM: the last read goes through a descriptor of
// its own, so a guard kept per open file would not pass.
bool never_steps_back_nor_repeats() {
    long long before = Clock::now();
    Clock::adjust(-SECOND);
    long long first = Clock::now();
    __s64 second = 0;
    int own = open(KERNELL_CLOCK_DEVICE, O_RDONLY);
    bool read = own >= 0 && ioctl(own, KERNELL_CLOCK_GET, &second) == 0;
    Clock::adjust(SECOND);
    return read && first > before && second > first;
}

// A forward correction, the one PTP makes when this vehicle lags the master,
// shows in full on the next read.
bool a_forward_correction_shows_at_once() {
    long long before = Clock::now();
    Clock::adjust(2 * SECOND);
    return Clock::now() >= before + 2 * SECOND;
}

// Every process of the VM reads the one clock in the kernel, so a correction
// made by one, the gateway's PTP, is seen by all the others.
bool one_process_corrects_and_another_sees_it() {
    long long before = Clock::now();
    pid_t child = fork();
    if (child == 0) {
        // A descriptor of its own, not the one inherited: an offset kept per
        // open file would pass the test otherwise.
        int own = open(KERNELL_CLOCK_DEVICE, O_RDONLY);
        __s64 delta = 5 * SECOND;
        _exit(own >= 0 && ioctl(own, KERNELL_CLOCK_ADJUST, &delta) == 0 ? 0 : 1);
    }
    int status = 0;
    waitpid(child, &status, 0);
    bool seen = Clock::now() >= before + 5 * SECOND;
    Clock::adjust(-5 * SECOND);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0 && seen;
}

}  // namespace

int main() {
    bool monotonic = false;
    bool forward = false;
    bool shared = false;
    try {
        monotonic = never_steps_back_nor_repeats();
        forward = a_forward_correction_shows_at_once();
        shared = one_process_corrects_and_another_sees_it();
    } catch (const std::exception &error) {
        std::printf("CLOCK error: %s\n", error.what());
    }
    std::printf("CLOCK monotonic=%d forward=%d shared=%d\n", monotonic, forward, shared);
    std::fflush(stdout);
    reboot(RB_POWER_OFF);
    return 0;
}
