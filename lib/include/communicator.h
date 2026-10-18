#ifndef GPS_H_
#define GPS_H_

#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <cerrno>
#include <stdexcept>

#include "kernel/kernell_gps.h"
#include "lib/include/utils/traits.h"

class GPS {
 public:
    // Neither call can fail on a descriptor that opened: the commands are the
    // driver's own and the argument is always a valid address.
    static int quadrant() {
        short value;
        ioctl(device(), KERNELL_GPS_GET, &value);
        return value;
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
        int fd = open(KERNELL_GPS_DEVICE, O_RDONLY | O_CLOEXEC);
        if (fd >= 0) {
            return fd;
        }
        int module = open(Traits<GPS>::MODULE, O_RDONLY | O_CLOEXEC);
        if (module < 0) {
            throw std::runtime_error("the gps driver is neither loaded nor in the image");
        }
        long loaded = syscall(SYS_finit_module, module, "", 0);
        int error = errno;
        close(module);
        if (loaded != 0 && error != EEXIST) {
            throw std::runtime_error("failed to load the gps driver");
        }
        fd = open(KERNELL_GPS_DEVICE, O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            throw std::runtime_error("the gps driver loaded but its device is missing");
        }
        return fd;
    }
};

#endif  // GPS_H_
