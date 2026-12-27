#pragma once
// The fan speed from the heatsink temperature: the curve the board's PC tool ran
// (old_bare/104_psucontrol getFanPwmVal), now on the board. Three states with hysteresis:
//   off     -> control at >= 32 degC (the turn it switches still answers 0)
//   control -> off at <= 30 degC, -> full at >= 40 degC, else (T - 30) x 80 + 100 per mille
//   full    -> control at <= 38 degC
#include <cstdint>

namespace App {

class FanCurve {
public:
    enum class State : std::uint8_t { off, control, full };

    /// Per mille for this temperature; call once per new reading.
    constexpr std::uint16_t update(std::int16_t celsius) {
        switch(state_) {
        case State::off:
            if(celsius >= 32) { state_ = State::control; }
            return 0;
        case State::control:
            if(celsius <= 30) {
                state_ = State::off;
                return 0;
            }
            if(celsius >= 40) {
                state_ = State::full;
                return 1000;
            }
            return controlled(celsius);
        case State::full:
            if(celsius <= 38) {
                state_ = State::control;
                return controlled(celsius);
            }
            return 1000;
        }
        return 1000;
    }

    [[nodiscard]] constexpr State state() const { return state_; }

private:
    static constexpr std::uint16_t controlled(std::int16_t celsius) {
        return static_cast<std::uint16_t>((celsius - 30) * 80 + 100);
    }

    State state_{State::off};
};

}   // namespace App
