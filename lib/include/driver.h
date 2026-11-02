/**
 * driver.h
 * INE5424
 *
 * Opens one of our kernel drivers, loading its module first if no process of
 * the VM has done it yet.
 */

#ifndef DRIVER_H_
#define DRIVER_H_

#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cerrno>
#include <stdexcept>
#include <string>

inline int open_driver(const char *device, const char *module, const char *parameters) {
    int fd = open(device, O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        return fd;
    }
    int image = open(module, O_RDONLY | O_CLOEXEC);
    if (image < 0) {
        throw std::runtime_error(std::string(module) + " is not in the image");
    }
    // Components start together; the losers of the race get EEXIST.
    long loaded = syscall(SYS_finit_module, image, parameters, 0);
    int error = errno;
    close(image);
    if (loaded != 0 && error != EEXIST) {
        throw std::runtime_error(std::string("failed to load ") + module);
    }
    fd = open(device, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        throw std::runtime_error(std::string(device) + " is missing");
    }
    return fd;
}

#endif  // DRIVER_H_
