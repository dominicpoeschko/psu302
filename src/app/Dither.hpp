#pragma once
// 18-bit setpoints from 16-bit DACs: the low two bits of the 18-bit code select how many of four
// consecutive DAC updates get one LSB more (the thesis' "PWM the output of the DACs to get a
// resolution of 18 bit"). The RC filters in front of the error amplifiers (4.7k / 100 nF, R21/C84 and
// R22/C85 on the schematic: about 340 Hz) average the four phases; at a 50 kHz update the
// pattern repeats at 12.5 kHz.
//
// The pattern is the one the board's first firmware used (302_psu stm32f4xx_it.c):
//   fraction 1: +1 in phase 0           (1/4)
//   fraction 2: +1 in phases 0 and 2    (2/4, evenly spread)
//   fraction 3: +1 in phases 1, 2 and 3 (3/4)
// so the mean over the four phases is exactly code18 / 4.
#include <algorithm>
#include <cstdint>

namespace App::Dither {

inline constexpr std::uint32_t maxCode18 = (1U << 18) - 1;

/// The 16-bit DAC code for one update of the four-phase cycle.
constexpr std::uint16_t phaseCode(std::uint32_t code18,
                                  unsigned      phase) {
    code18                  = std::min(code18, maxCode18);
    auto const     base     = static_cast<std::uint16_t>(code18 >> 2);
    unsigned const fraction = code18 & 3U;
    phase &= 3U;
    bool const up = fraction == 1 ? phase == 0
                  : fraction == 2 ? (phase == 0 || phase == 2)
                  : fraction == 3 ? phase != 0
                                  : false;
    // The top code has no LSB above it: 0xFFFF stays (the four phases then average a
    // fraction low, the last quarter LSB of full scale).
    if(up && base != 0xFFFF) { return static_cast<std::uint16_t>(base + 1); }
    return base;
}

/// The sum of the four phases: 4 x the mean, i.e. code18 itself wherever the top does not clip.
constexpr std::uint32_t cycleSum(std::uint32_t code18) {
    std::uint32_t s = 0;
    for(unsigned p = 0; p < 4; ++p) { s += phaseCode(code18, p); }
    return s;
}

static_assert(cycleSum(0) == 0);
static_assert(cycleSum(5) == 5);
static_assert(cycleSum(6) == 6);
static_assert(cycleSum(7) == 7);
static_assert(cycleSum(0x3FFFC) == 0x3FFFC);

}   // namespace App::Dither
