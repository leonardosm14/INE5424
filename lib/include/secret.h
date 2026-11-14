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
    static unsigned long long value() {
        char text[1024] = {};
        std::FILE *cmdline = std::fopen("/proc/cmdline", "r");

        std::size_t length = std::fread(text, 1, sizeof(text) - 1, cmdline);
        std::fclose(cmdline);
        text[length] = '\0';

        const char *secret = std::strstr(text, "so2.secret=");
        secret += std::strlen("so2.secret=");
        return std::strtoull(secret, nullptr, 16);
    }

 private:
    static const std::size_t DIGITS = 16;
};

#endif  // SECRET_H_
