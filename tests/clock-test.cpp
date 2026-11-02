/**
 * clock-test.cpp
 * INE5424
 *
 * Booted instead of the vehicle: checks the clock driver, prints one CLOCK
 * line for run-clock.sh and powers off.
 */

#include <sys/reboot.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <exception>

#include "lib/include/clock.h"

namespace {

const long long SECOND = 1000000000LL;

// After a backward correction the time still moves forward, for every
// descriptor of the VM.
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

bool a_forward_correction_shows_at_once() {
    long long before = Clock::now();
    Clock::adjust(2 * SECOND);
    return Clock::now() >= before + 2 * SECOND;
}

// A correction made by one process is seen by another.
bool one_process_corrects_and_another_sees_it() {
    long long before = Clock::now();
    pid_t child = fork();
    if (child == 0) {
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
