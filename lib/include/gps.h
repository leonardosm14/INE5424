#ifndef GPS_H_
#define GPS_H_

#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <stdexcept>

#include "kernel/kernell_gps.h"
#include "lib/include/position.h"
#include "lib/include/utils/traits.h"

class GPS {
 public:
    // Where the vehicle is right now. The quadrant is the position's to say.
    static Position position() {
        kernell_gps_position value = {};
        if (ioctl(device(), KERNELL_GPS_GET, &value) != 0) {
            throw std::runtime_error("the gps driver did not answer a position");
        }
        return Position(value.x, value.y);
    }

 private:
    // Opened once per process, and inherited across fork like any descriptor.
    static int device() {
        static int fd = open_device();
        return fd;
    }

    // A machine that does not drive, an RSU, is told its quadrant on the kernel
    // command line, and a vehicle that has to follow a known route is told the
    // route, so a test knows when it changes quadrant. The driver is loaded
    // with whichever it is told. Left out, the driver moves the vehicle on its own.
    static void parameters(char *into, unsigned int size) {
        into[0] = '\0';
        std::FILE *cmdline = std::fopen("/proc/cmdline", "r");
        if (cmdline == nullptr) {
            return;
        }
        char text[1024] = {};
        std::size_t length = std::fread(text, 1, sizeof(text) - 1, cmdline);
        std::fclose(cmdline);
        text[length] = '\0';

        const char *route_key = "so2.route=";
        const char *route = std::strstr(text, route_key);
        if (route != nullptr) {
            route += std::strlen(route_key);
            // Only digits and commas reach the module loader, nothing it would
            // read as another parameter.
            std::size_t span = std::strspn(route, "0123456789,");
            if (span > 0 && span < 40) {
                std::snprintf(into, size, "route=%.*s", static_cast<int>(span), route);
            }
            return;
        }

        const char *key = "so2.quadrant=";
        const char *found = std::strstr(text, key);
        if (found == nullptr) {
            return;
        }
        char digit = found[std::strlen(key)];
        if (digit >= '1' && digit <= '4') {
            std::snprintf(into, size, "quadrant=%c", digit);
        }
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
        char arguments[64];
        parameters(arguments, sizeof(arguments));
        long loaded = syscall(SYS_finit_module, module, arguments, 0);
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
