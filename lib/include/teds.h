/**
 * teds.h
 * INE5424
 *
 * The data types of the Interest/Response messages, as IEEE 1451 TEDS unit
 * codes: the exponents of the seven SI base units, four bits each, offset by 8.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef TEDS_H_
#define TEDS_H_

#include <cstdint>

namespace TEDS {

constexpr std::uint32_t unit(int m, int kg, int s, int A, int K, int mol, int cd) {
    return static_cast<std::uint32_t>(m + 8) | static_cast<std::uint32_t>(kg + 8) << 4 |
           static_cast<std::uint32_t>(s + 8) << 8 | static_cast<std::uint32_t>(A + 8) << 12 |
           static_cast<std::uint32_t>(K + 8) << 16 | static_cast<std::uint32_t>(mol + 8) << 20 |
           static_cast<std::uint32_t>(cd + 8) << 24;
}

//                                              m  kg   s  A  K mol cd
constexpr std::uint32_t DISTANCE         = unit(1,  0,  0, 0, 0, 0, 0);
constexpr std::uint32_t VELOCITY         = unit(1,  0, -1, 0, 0, 0, 0);
constexpr std::uint32_t ANGULAR_VELOCITY = unit(0,  0, -1, 0, 0, 0, 0);
constexpr std::uint32_t TEMPERATURE      = unit(0,  0,  0, 0, 1, 0, 0);
constexpr std::uint32_t PRESSURE         = unit(-1, 1, -2, 0, 0, 0, 0);
constexpr std::uint32_t VOLTAGE          = unit(2,  1, -3, -1, 0, 0, 0);

}  // namespace TEDS

#endif  // TEDS_H_
