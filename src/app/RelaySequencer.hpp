#pragma once
// The two latching relays (K1 output, K2 sense): each has a set and a reset coil, switched by a
// pulse on one of them; the relay stays where it was put. The pulse is 20 ms: K2 (Omron G6SK-2F,
// 12 V) needs at least 10 ms (data sheet, "Min. set/reset pulse width"), K1 (Panasonic ADW1212HLW)
// takes up to 15 ms to set or reset at the rated coil voltage (product data). The board's first
// firmware pulsed 5 ms - it switched on the bench, with no margin. One pulse at a time on the whole board - never set and reset of one relay together, and
// the 12 V supply never carries two coils - and the target state is applied in the order the
// sense relay needs: on = output relay first, then sense to the terminals; off = sense to the
// inside first, then the output relay.
//
// Both setpoints (voltage and current limit, main.cpp) are 0 while a relay moves (setpointLive()): the sense relay K2 is a
// changeover whose common is the regulator's feedback input V_SENSE+ (schematic: only C64 4.7 nF
// and a 33 V clamp on it), so while its contact is in flight the feedback floats and the regulator
// drove the output up - measured 2026-10-07 at 5 V set: up to 9.7 V for 0.4-0.9 ms, in about half
// the switchings, plus 0.4 V for 40 us when the output relay closed. With the setpoint at 0 the
// regulator pulls down instead. Before the first coil of a switching the setpoint has been 0 for
// SetpointSettle (the DAC's filter R21 4.7k x C84 100n = 0.47 ms: 10 time constants); when on,
// the setpoint comes back once both relays sit, through the same filter.
//
// urgentOff() is the way out when the input fails (Controller: inputLow): the output relay K1 opens
// first, then K2. K1 is what matters: a latching K1 left closed through a power loss puts the
// regulator's start-up on X2 at the next power-up (measured 2026-10-08: 13.5 V for ~12 ms at 5 V
// set). With K1 first the output is disconnected SetpointSettle + one Pulse after the decision
// instead of SetpointSettle + 2 Pulses + Recovery. The SetpointSettle wait stays: K1 opening while
// the load still draws its current kicked X2 to +10 / -4 V for < 60 us through the load leads'
// inductance (0.85 A, measured 2026-10-08 with it skipped); with the setpoint at 0 for 5 ms first
// the current is gone. A coil already being driven finishes its pulse first.
//
// Pure: update(now) says which coil to drive now; the caller sets that pin and clears the others.
#include <chrono>
#include <cstdint>

namespace App {

enum class Coil : std::uint8_t { none, powerSet, powerReset, signalSet, signalReset };

template<typename TimePoint>
class RelaySequencer {
public:
    using Duration = typename TimePoint::duration;
    static constexpr Duration pulse
      = std::chrono::duration_cast<Duration>(std::chrono::milliseconds{20});
    static constexpr Duration recovery
      = std::chrono::duration_cast<Duration>(std::chrono::milliseconds{5});
    static constexpr Duration setpointSettle
      = std::chrono::duration_cast<Duration>(std::chrono::milliseconds{5});

    /// Ask for the output on or off; done when isOn() == on and !busy(). Ignored while an urgentOff()
    /// is still being carried out.
    constexpr void request(bool on) {
        if(!urgent_) { wanted_ = on; }
    }

    /// Off now, the output relay first (see the comment at the top).
    constexpr void urgentOff() {
        wanted_ = false;
        urgent_ = true;
    }

    [[nodiscard]] constexpr bool urgent() const { return urgent_; }

    /// Forget what the relays are believed to be in: the next update pulses both into the wanted
    /// state (at boot nothing is known - a latching relay keeps its state through a reset).
    constexpr void unknownState() {
        powerKnown_  = false;
        signalKnown_ = false;
    }

    constexpr Coil update(TimePoint now) {
        if(setpointLive()) {
            lastLive_ = now;
            everLive_ = true;
        }
        if(active_ != Coil::none) {
            if(now - since_ < pulse) { return active_; }
            finish(active_);
            active_ = Coil::none;
            since_  = now;
        }
        if(urgent_ && isOff()) { urgent_ = false; }
        if(now - since_ < recovery) { return Coil::none; }
        Coil const next = nextCoil();
        // the first coil of a switching away from "on": the setpoint must have been 0 long enough
        if(next != Coil::none && everLive_ && now - lastLive_ < setpointSettle) {
            return Coil::none;
        }
        if(next != Coil::none) {
            active_ = next;
            since_  = now;
        }
        return active_;
    }

    [[nodiscard]] constexpr bool isOn() const {
        return powerKnown_ && power_ && signalKnown_ && signal_;
    }

    [[nodiscard]] constexpr bool isOff() const {
        return powerKnown_ && !power_ && signalKnown_ && !signal_;
    }

    [[nodiscard]] constexpr bool busy() const {
        return active_ != Coil::none || nextCoil() != Coil::none;
    }

    [[nodiscard]] constexpr bool wanted() const { return wanted_; }

    /// May the DAC carry the voltage setpoint? Only while on is wanted and both relays sit on -
    /// otherwise the caller writes 0 (see the comment at the top).
    [[nodiscard]] constexpr bool setpointLive() const { return wanted_ && isOn() && !busy(); }

private:
    [[nodiscard]] constexpr Coil nextCoil() const {
        if(wanted_) {
            if(!powerKnown_ || !power_) { return Coil::powerSet; }
            if(!signalKnown_ || !signal_) { return Coil::signalSet; }
        } else if(urgent_) {
            if(!powerKnown_ || power_) { return Coil::powerReset; }
            if(!signalKnown_ || signal_) { return Coil::signalReset; }
        } else {
            if(!signalKnown_ || signal_) { return Coil::signalReset; }
            if(!powerKnown_ || power_) { return Coil::powerReset; }
        }
        return Coil::none;
    }

    constexpr void finish(Coil c) {
        switch(c) {
        case Coil::powerSet:
            power_      = true;
            powerKnown_ = true;
            break;
        case Coil::powerReset:
            power_      = false;
            powerKnown_ = true;
            break;
        case Coil::signalSet:
            signal_      = true;
            signalKnown_ = true;
            break;
        case Coil::signalReset:
            signal_      = false;
            signalKnown_ = true;
            break;
        case Coil::none: break;
        }
    }

    bool      wanted_{false};
    bool      power_{false};
    bool      signal_{false};
    bool      powerKnown_{false};
    bool      signalKnown_{false};
    Coil      active_{Coil::none};
    TimePoint since_{};
    TimePoint lastLive_{};
    bool      everLive_{false};
    bool      urgent_{false};
};

}   // namespace App
