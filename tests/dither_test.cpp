// Dither.hpp: every 18-bit code's four phases average to code / 4 and differ by at most one LSB;
// the pattern is the board's first firmware's.
#include "app/Dither.hpp"

#include "Check.hpp"

#include <array>

int main() {
    using App::Dither::phaseCode;

    Test::testCase(
      "the four phases sum to the 18-bit code (all codes but the last LSB of the top)");
    bool sumsOk   = true;
    bool spreadOk = true;
    for(std::uint32_t code = 0; code <= App::Dither::maxCode18; ++code) {
        std::uint32_t sum = 0;
        std::uint32_t lo  = 0xFFFF;
        std::uint32_t hi  = 0;
        for(unsigned p = 0; p < 4; ++p) {
            std::uint32_t const c = phaseCode(code, p);
            sum += c;
            lo = c < lo ? c : lo;
            hi = c > hi ? c : hi;
        }
        if(code < (0xFFFFU << 2) && sum != code) { sumsOk = false; }
        if(hi - lo > 1) { spreadOk = false; }
    }
    Test::check(sumsOk, "sum of four phases == code18");
    Test::check(spreadOk, "phases differ by at most one LSB");

    Test::testCase("the pattern of the first firmware (302_psu stm32f4xx_it.c)");
    std::array<std::array<std::uint16_t, 4>, 4> const expected{
      {{100, 100, 100, 100}, {101, 100, 100, 100}, {101, 100, 101, 100}, {100, 101, 101, 101}}
    };
    for(std::uint32_t fraction = 0; fraction < 4; ++fraction) {
        for(unsigned p = 0; p < 4; ++p) {
            Test::check(phaseCode((100U << 2) | fraction, p) == expected[fraction][p],
                        "phase code");
        }
    }

    Test::testCase("the top clips, a code above 18 bits is the top");
    Test::check(phaseCode(App::Dither::maxCode18, 0) == 0xFFFF, "top phase 0");
    Test::check(phaseCode(App::Dither::maxCode18, 3) == 0xFFFF, "top phase 3");
    Test::check(phaseCode(1U << 20, 1) == 0xFFFF, "clamped");
    Test::check(phaseCode(5, 4) == phaseCode(5, 0), "phase wraps at 4");
    return Test::finish();
}
