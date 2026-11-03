/**
 * clock.h
 * INE5424
 *
 * The VM's synchronised clock, kept by the kernell_clock driver: the kernel's
 * time plus the offset the PTP adjusts. It never goes back nor repeats.
 */

#ifndef CLOCK_H_
#define CLOCK_H_

#include <sys/ioctl.h>
#include <time.h>

#include "kernel/kernell_clock.h"
#include "lib/include/driver.h"
#include "lib/include/utils/traits.h"

class Clock {
 public:
    static long long now() {
        __s64 value;
        ioctl(device(), KERNELL_CLOCK_GET, &value);
        return value;
    }

    static void adjust(long long delta) {
        __s64 value = delta;
        ioctl(device(), KERNELL_CLOCK_ADJUST, &value);
    }

    // The time the driver adds its offset to.
    static long long kernel() {
        timespec time;
        clock_gettime(CLOCK_MONOTONIC, &time);
        return time.tv_sec * 1000000000LL + time.tv_nsec;
    }

 private:
    static int device() {
        static int fd = open_driver(KERNELL_CLOCK_DEVICE, Traits<Clock>::MODULE, "");
        return fd;
    }
};

#endif  // CLOCK_H_
