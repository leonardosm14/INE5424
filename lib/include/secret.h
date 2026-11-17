/**
 * secret.h
 * INE5424
 *
 * The fleet's secret, 16 hex digits given on the kernel command line as
 * so2.secret=. The RSUs send their key XORed with it.
 */

#ifndef SECRET_H_
#define SECRET_H_

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

class Secret {
 public:
    // Without one an RSU would hand out its key in the clear, so it throws.
    static unsigned long long value() {
        char text[1024] = {};
        std::FILE *cmdline = std::fopen("/proc/cmdline", "r");
        if (cmdline == nullptr) {
            throw std::runtime_error("cannot read /proc/cmdline");
        }
        std::size_t length = std::fread(text, 1, sizeof(text) - 1, cmdline);
        std::fclose(cmdline);
        text[length] = '\0';

        const char *secret = std::strstr(text, "so2.secret=");
        if (secret == nullptr) {
            throw std::runtime_error("so2.secret= is not on the kernel command line");
        }
        return std::strtoull(secret + std::strlen("so2.secret="), nullptr, 16);
    }
};

#endif  // SECRET_H_
