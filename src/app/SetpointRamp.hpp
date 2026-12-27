#pragma once
// The voltage setpoint rises at a limited rate and falls at once. A step up made the regulator slew
// at its own limit (~17.5 V/ms, measured 2026-10-07 at switch-on), saturate and overshoot: 0 -> 5 V
// gave 5.33 V for ~20 us and a second ring. Following a ramp of RisePerMs it does not saturate.
// Falling is not limited: switching off needs the setpoint at 0 before the sense relay moves
// (RelaySequencer.hpp), and the output can only fall as fast as the load discharges it anyway.
//
// Pure: update(target, now) returns the code to write; codes are the DAC's (Scaling.hpp).
#include "Scaling.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>

namespace App {

template<typename TimePoint>
class SetpointRamp {
public:
    using Duration = typename TimePoint::duration;

    // 1 V/ms in 18-bit voltage codes: 2^18 codes are 36.864 V (Scaling.hpp VoltPerCode*), so
    // 1 V = 8 / 1125 x 1e6 codes = 7111.1 codes; per microsecond 7.111 - kept as a fraction.
    static constexpr std::int64_t riseCodesPerSecondNum
      = Scaling::voltPerCodeDen * 1'000'000 * 1'000;   // 1 V/ms = 1000 V/s, in uV
    static constexpr std::int64_t riseCodesPerSecondDen = Scaling::voltPerCodeNum;

    constexpr std::uint32_t update(std::uint32_t target,
                                   TimePoint     now) {
        if(!started_) {   // from 0, the DAC's state at reset
            started_ = true;
            last_    = now;
        }
        if(target <= code_) {   // down (or equal): at once
            code_ = target;
            last_ = now;
            return code_;
        }
        auto const us = std::chrono::duration_cast<std::chrono::microseconds>(now - last_).count();
        auto const step = us * riseCodesPerSecondNum / (riseCodesPerSecondDen * 1'000'000);
        if(step <= 0) { return code_; }   // not one code yet: keep last_, so the time adds up
        code_
          = static_cast<std::uint32_t>(std::min<std::int64_t>(target, std::int64_t{code_} + step));
        last_ = now;
        return code_;
    }

private:
    std::uint32_t code_{0};
    TimePoint     last_{};
    bool          started_{false};
};

}   // namespace App
