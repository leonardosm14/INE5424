/**
 * teds.h
 * INE5424
 *
 * Unit codes in the manner of IEEE 1451 TEDS: the exponents of the seven SI
 * base units, four bits each, offset by 8. Our own layout, 28 bits in all, so
 * a code never reaches the Protocol's escape ports.
 */

#ifndef TEDS_H_
#define TEDS_H_

#include <cstdint>

namespace TEDS {

constexpr std::uint32_t unit(int m, int kg, int s, int A, int K, int mol, int cd) {
    const int exponents[] = {m, kg, s, A, K, mol, cd};
    std::uint32_t code = 0;
    for (int i = 0; i < 7; ++i) {
        code |= static_cast<std::uint32_t>(exponents[i] + 8) << (4 * i);
    }
    return code;
}

//                                              m  kg   s   A  K mol cd
constexpr std::uint32_t DISTANCE         = unit(1,  0,  0,  0, 0, 0, 0);
constexpr std::uint32_t VELOCITY         = unit(1,  0, -1,  0, 0, 0, 0);
constexpr std::uint32_t ANGULAR_VELOCITY = unit(0,  0, -1,  0, 0, 0, 0);
constexpr std::uint32_t TEMPERATURE      = unit(0,  0,  0,  0, 1, 0, 0);
constexpr std::uint32_t PRESSURE         = unit(-1, 1, -2,  0, 0, 0, 0);
constexpr std::uint32_t VOLTAGE          = unit(2,  1, -3, -1, 0, 0, 0);

}  // namespace TEDS

#endif  // TEDS_H_
