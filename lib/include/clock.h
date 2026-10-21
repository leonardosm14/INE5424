/**
 * clock.h
 * INE5424
 *
 * The vehicle's synchronised time, as the library reads and corrects it. The
 * clock itself lives in the kernel, in the kernell_clock driver: the kernel's own
 * time plus an offset the PTP adjusts, never going back nor repeating. Every
 * process of the VM opens the same device, so they all read one time, and
 * nothing here is per process. The first call loads the driver if no process
 * has yet; the application never knows it exists.
 *
 * kernel() is the time the driver starts from, CLOCK_MONOTONIC being the
 * kernel's ktime_get(). The PTP measures with it, plus the corrections it made
 * itself: right after a backward correction the driver holds the clock still,
 * and an exchange timed on a clock held still measures nothing.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef CLOCK_H_
#define CLOCK_H_

#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <cerrno>
#include <stdexcept>

#include "kernel/kernell_clock.h"
#include "lib/include/utils/traits.h"

class Clock {
 public:
    // Neither call can fail on a descriptor that opened: the commands are the
    // driver's own and the argument is always a valid address.
    static long long now() {
        __s64 value;
        ioctl(device(), KERNELL_CLOCK_GET, &value);
        return value;
    }

    static long long kernel() {
        timespec time;
        clock_gettime(CLOCK_MONOTONIC, &time);
        return static_cast<long long>(time.tv_sec) * 1000000000LL + time.tv_nsec;
    }

    static void adjust(long long delta) {
        __s64 value = delta;
        ioctl(device(), KERNELL_CLOCK_ADJUST, &value);
    }

 private:
    // Opened once per process, and inherited across fork like any descriptor.
    static int device() {
        static int fd = open_device();
        return fd;
    }

    // Every component starts at once, so several may try to load the driver
    // together. The kernel lets one in and answers EEXIST to the others once it
    // is loaded, and by then misc_register has already created the node.
    static int open_device() {
        int fd = open(KERNELL_CLOCK_DEVICE, O_RDONLY | O_CLOEXEC);
        if (fd >= 0) {
            return fd;
        }
        int module = open(Traits<Clock>::MODULE, O_RDONLY | O_CLOEXEC);
        if (module < 0) {
            throw std::runtime_error("the clock driver is neither loaded nor in the image");
        }
        long loaded = syscall(SYS_finit_module, module, "", 0);
        int error = errno;
        close(module);
        if (loaded != 0 && error != EEXIST) {
            throw std::runtime_error("failed to load the clock driver");
        }
        fd = open(KERNELL_CLOCK_DEVICE, O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            throw std::runtime_error("the clock driver loaded but its device is missing");
        }
        return fd;
    }
};

#endif  // CLOCK_H_
