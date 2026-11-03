/**
 * gps.h
 * INE5424
 *
 * The VM's position, from the kernell_gps driver. The kernel command line may
 * pin the machine (so2.quadrant=N, the RSUs) or give it a route
 * (so2.route=x0,y0,x1,y1,accel); otherwise the driver drives it at random.
 */

#ifndef GPS_H_
#define GPS_H_

#include <sys/ioctl.h>

#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

#include "kernel/kernell_gps.h"
#include "lib/include/driver.h"
#include "lib/include/position.h"
#include "lib/include/utils/traits.h"

class GPS {
 public:
    static Position position() {
        kernell_gps_position value = {};
        if (ioctl(device(), KERNELL_GPS_GET, &value) != 0) {
            throw std::runtime_error("the gps driver did not answer");
        }
        return Position(value.x, value.y);
    }

 private:
    static int device() {
        static int fd = open_driver(KERNELL_GPS_DEVICE, Traits<GPS>::MODULE, parameters().c_str());
        return fd;
    }

    // Only digits and commas are passed on to the module loader.
    static std::string parameters() {
        char text[1024] = {};
        std::FILE *cmdline = std::fopen("/proc/cmdline", "r");
        if (cmdline == nullptr) {
            return "";
        }
        std::size_t length = std::fread(text, 1, sizeof(text) - 1, cmdline);
        std::fclose(cmdline);
        text[length] = '\0';

        const char *route = std::strstr(text, "so2.route=");
        if (route != nullptr) {
            route += std::strlen("so2.route=");
            std::size_t span = std::strspn(route, "0123456789,");
            if (span > 0 && span < 40) {
                return "route=" + std::string(route, span);
            }
            return "";
        }
        const char *quadrant = std::strstr(text, "so2.quadrant=");
        if (quadrant != nullptr) {
            char digit = quadrant[std::strlen("so2.quadrant=")];
            if (digit >= '1' && digit <= '4') {
                return std::string("quadrant=") + digit;
            }
        }
        return "";
    }
};

#endif  // GPS_H_
