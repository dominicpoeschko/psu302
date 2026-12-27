#pragma once
// The channel's decisions, without hardware: setpoints, the output on or off, the fan, the faults
// that switch the output off, the calibration. main.cpp feeds it what the hardware measured and
// drives the hardware from what it says; the host tests drive it directly.
//
// Safety rules (the analog loop regulates on its own - these are what the firmware adds):
// - the heatsink above OverTemperature, or no heatsink reading for SensorMissingAfter: output off,
//   and it does not come back on until asked again with the fault gone; before the first
//   reading after boot it cannot be switched on at all
// - an ADC that stopped converting is reported (the output stays as it is: the loop does not need
//   the ADCs)
// - a host that goes quiet for linkTimeout with the output on: output off (0 = no timeout, the
//   member's default; the firmware sets 5 s in main.cpp)
// - the input failing (a mains loss): InputFailSamples conversions in a row below InputFailMillivolts
//   with the output on switch it off at once, the output relay first (takePowerFail() tells main.cpp
//   to use RelaySequencer::urgentOff()); latched as inputLow until the next SetEnabled, and switching
//   on is refused below InputOkMillivolts. Measured 2026-10-08 with a DC input: the board itself stops
//   at ~11.4 V and its relays still switch at 11.5 V; the 8 x 4700 uF behind the bridge sag ~29 V/s
//   at 1 A, so 13.5 V leaves ~2 V for the 5 ms setpoint settle and the 20 ms pulse that opens K1
// - storing the calibration is refused while the output is on (the flash erase stalls the
//   processor for up to 2 s)
#include "FanCurve.hpp"
#include "Protocol.hpp"
#include "Scaling.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <limits>
#include <mp-units/systems/si.h>
#include <optional>
#include <variant>

namespace App {

template<typename TimePoint>
class Controller {
public:
    using Duration = typename TimePoint::duration;

    static constexpr std::int16_t overTemperature   = 80;   // degC at the heatsink sensor
    static constexpr std::int16_t overTemperatureOk = 70;   // a fault clears below this
    static constexpr Duration     sensorMissingAfter
      = std::chrono::duration_cast<Duration>(std::chrono::seconds{5});
    static constexpr Duration adcStaleAfter
      = std::chrono::duration_cast<Duration>(std::chrono::seconds{1});
    Duration                      linkTimeout{};   // 0: none
    static constexpr std::int32_t inputFailMillivolts = 13'500;
    static constexpr std::int32_t inputOkMillivolts   = 14'000;
    static constexpr int          inputFailSamples    = 2;

    /// What a command asks the hardware for beyond the controller's own state.
    struct Effect {
        std::optional<Protocol::Report> reply;
        bool                            storeCalibration{false};
    };

    explicit constexpr Controller(TimePoint now)
      : lastTemperature_{now}
      , lastHost_{now}
      , lastVoltage_{now}
      , lastCurrent_{now} {}

    // commands

    constexpr Effect handle(Protocol::Command const& c,
                            TimePoint                now) {
        lastHost_ = now;
        return std::visit([&](auto const& cmd) { return run(cmd); }, c);
    }

    /// The calibration found in flash at boot (or the defaults when there was none).
    constexpr void loadedCalibration(Scaling::Calibration const& c,
                                     bool                        fromFlash) {
        cal_    = c;
        stored_ = fromFlash;
    }

    /// main.cpp reports how the store went.
    constexpr Protocol::Report stored(bool ok) {
        stored_ = ok;
        if(!ok) { return Protocol::Ack{Protocol::Ack::Code::flashError}; }
        return Protocol::CalibrationReport{cal_, stored_};
    }

    // measurements

    constexpr void temperature(std::int16_t celsius,
                               TimePoint    now) {
        heatsink_        = degC(celsius);
        lastTemperature_ = now;
        fanAuto_         = fan_.update(celsius);
    }

    constexpr void voltageSample(std::int32_t raw28,
                                 TimePoint    now) {
        voltageRaw_  = raw28;
        lastVoltage_ = now;
    }

    constexpr void currentSample(std::int32_t raw28,
                                 TimePoint    now) {
        currentRaw_  = raw28;
        lastCurrent_ = now;
    }

    /// The mean over 100 ms, for the status.
    constexpr void inputCounts(std::uint32_t counts) { inputCounts_ = counts; }

    /// Every single conversion of the input (6.25 ms apart): the power-fail check.
    constexpr void inputSample(std::uint32_t counts) {
        input_      = milliVolts(static_cast<std::int32_t>(Scaling::inputMillivolts(counts, cal_)));
        lowSamples_ = input_ < milliVolts(inputFailMillivolts) ? lowSamples_ + 1 : 0;
        if(on_ && lowSamples_ >= inputFailSamples) {
            on_        = false;
            inputLow_  = true;
            powerFail_ = true;
        }
    }

    /// True once after the input check switched the output off: the relays go urgently.
    constexpr bool takePowerFail() {
        bool const r = powerFail_;
        powerFail_   = false;
        return r;
    }

    constexpr void regulation(bool cc,
                              bool cv) {
        cc_ = cc;
        cv_ = cv;
    }

    constexpr void fanRpm(std::uint16_t rpm) { rpm_ = rpm; }

    /// The safety rules; call once a main-loop turn.
    constexpr void update(TimePoint now) {
        std::uint8_t f = 0;
        if(heatsink_ != noHeatsinkReading && heatsink_ >= degC(overTemperature)) {
            overTemperature_ = true;
        }
        if(heatsink_ != noHeatsinkReading && heatsink_ < degC(overTemperatureOk)) {
            overTemperature_ = false;
        }
        if(overTemperature_) { f |= bit(Protocol::Fault::overTemperature); }
        if(now - lastTemperature_ > sensorMissingAfter) {
            heatsink_ = noHeatsinkReading;
            f |= bit(Protocol::Fault::sensorMissing);
        }
        if(now - lastVoltage_ > adcStaleAfter || now - lastCurrent_ > adcStaleAfter) {
            f |= bit(Protocol::Fault::adcStale);
        }
        if(linkTimeout != Duration{} && on_ && now - lastHost_ > linkTimeout) { linkLost_ = true; }
        // latched until the next SetEnabled: a host that reconnects sees why the output is off
        if(linkLost_) { f |= bit(Protocol::Fault::linkLost); }
        if(inputLow_) { f |= bit(Protocol::Fault::inputLow); }
        faults_ = f;
        if(blocking() || linkLost_) { on_ = false; }
    }

    // what the hardware does

    [[nodiscard]] constexpr bool outputOn() const { return on_; }

    [[nodiscard]] constexpr std::uint32_t voltageCode() const {
        return Scaling::voltageCode(setUv_, cal_);
    }

    [[nodiscard]] constexpr std::uint32_t currentCode() const {
        return Scaling::currentCode(setUa_, cal_);
    }

    [[nodiscard]] constexpr std::uint16_t fanPermille() const {
        // a fault that switched the output off because of heat runs the fan flat out
        if(overTemperature_) { return 1000; }
        return fanOverride_ >= 0 ? static_cast<std::uint16_t>(fanOverride_) : fanAuto_;
    }

    [[nodiscard]] constexpr std::uint8_t faults() const { return faults_; }

    [[nodiscard]] constexpr Scaling::Calibration const& calibration() const { return cal_; }

    [[nodiscard]] constexpr Protocol::Status status() const {
        return Protocol::Status{
          .measuredMicrovolts
          = static_cast<std::int32_t>(Scaling::measuredMicrovolts(voltageRaw_, cal_)),
          .measuredMicroamps
          = static_cast<std::int32_t>(Scaling::measuredMicroamps(currentRaw_, cal_)),
          .inputMillivolts
          = static_cast<std::int32_t>(Scaling::inputMillivolts(inputCounts_, cal_)),
          .setMicrovolts   = static_cast<std::int32_t>(Scaling::voltageOfCode(voltageCode(), cal_)),
          .setMicroamps    = static_cast<std::int32_t>(Scaling::currentOfCode(currentCode(), cal_)),
          .heatsinkCelsius = heatsink_.numerical_value_in(mp_units::si::degree_Celsius),
          .fanRpm          = rpm_,
          .fanPermille     = fanPermille(),
          .outputOn        = on_,
          .constantCurrent = cc_,
          .constantVoltage = cv_,
          .faults          = faults_};
    }

private:
    // The readings in the wire's units (Protocol.hpp), the unit in the type. Celsius is an offset unit in mp-units: a
    // value is built with delta<> (kvasir_devices Quantities.hpp).
    using DegC       = mp_units::quantity<mp_units::si::degree_Celsius, std::int16_t>;
    using MilliVolts = mp_units::quantity<mp_units::si::milli<mp_units::si::volt>, std::int32_t>;

    static constexpr DegC degC(std::int16_t v) {
        return mp_units::delta<mp_units::si::degree_Celsius>(v);
    }

    static constexpr MilliVolts milliVolts(std::int32_t v) {
        return mp_units::delta<mp_units::si::milli<mp_units::si::volt>>(v);
    }

    // No reading yet (after boot) or none any more is a value of its own, not an empty std::optional: g++ 16 at -O3
    // took an empty optional's payload, inlined into its caller, for "maybe uninitialized" (psu302_fake under
    // -Werror; psu302/CLAUDE.md). The heatsink's is the wire's own "unknown", the input's lies below every limit.
    static constexpr DegC noHeatsinkReading
      = mp_units::delta<mp_units::si::degree_Celsius>(Protocol::Status::unknown);
    static constexpr MilliVolts noInputReading
      = mp_units::delta<mp_units::si::milli<mp_units::si::volt>>(
        std::numeric_limits<std::int32_t>::min());

    static constexpr std::uint8_t bit(Protocol::Fault f) { return static_cast<std::uint8_t>(f); }

    // Faults that keep the output off. An ADC going stale does not: the analog loop regulates
    // without it.
    [[nodiscard]] constexpr bool blocking() const {
        return (faults_
                & (bit(Protocol::Fault::overTemperature) | bit(Protocol::Fault::sensorMissing)))
            != 0;
    }

    constexpr Effect ack(Protocol::Ack::Code c) {
        return Effect{Protocol::Report{Protocol::Ack{c}}, false};
    }

    constexpr Effect run(Protocol::SetOutput const& c) {
        if(c.microvolts < 0 || c.microamps < 0) { return ack(Protocol::Ack::Code::badValue); }
        setUv_ = std::min(c.microvolts, Protocol::Limits::maxMicrovolts);
        setUa_ = std::min(c.microamps, Protocol::Limits::maxMicroamps);
        return ack(Protocol::Ack::Code::ok);
    }

    constexpr Effect run(Protocol::SetEnabled const& c) {
        // no heatsink reading yet (the first seconds after boot) is as good as a fault
        if(c.on
           && (blocking() || heatsink_ == noHeatsinkReading || input_ == noInputReading
               || input_ < milliVolts(inputOkMillivolts)))
        {
            return ack(Protocol::Ack::Code::refused);
        }
        on_       = c.on;
        linkLost_ = false;
        inputLow_ = false;
        return ack(Protocol::Ack::Code::ok);
    }

    constexpr Effect run(Protocol::SetFan const& c) {
        if(c.permille != Protocol::SetFan::automatic && (c.permille < 0 || c.permille > 1000)) {
            return ack(Protocol::Ack::Code::badValue);
        }
        fanOverride_ = c.permille;
        return ack(Protocol::Ack::Code::ok);
    }

    constexpr Effect run(Protocol::SetCalibration const& c) {
        if(!Scaling::plausible(c.cal)) { return ack(Protocol::Ack::Code::badValue); }
        cal_    = c.cal;
        stored_ = false;
        return Effect{Protocol::Report{Protocol::CalibrationReport{cal_, stored_}}, false};
    }

    constexpr Effect run(Protocol::StoreCalibration const&) {
        if(on_) { return ack(Protocol::Ack::Code::refused); }
        return Effect{std::nullopt, true};
    }

    constexpr Effect run(Protocol::Get const&) { return Effect{Protocol::Report{status()}, false}; }

    Scaling::Calibration cal_{};
    bool                 stored_{false};
    std::int32_t         setUv_{0};
    std::int32_t         setUa_{0};
    bool                 on_{false};
    bool                 linkLost_{false};
    bool                 inputLow_{false};
    bool                 powerFail_{false};
    int                  lowSamples_{0};
    MilliVolts           input_{noInputReading};   // the last single conversion (inputSample)
    bool                 overTemperature_{false};
    std::int16_t         fanOverride_{Protocol::SetFan::automatic};
    std::uint16_t        fanAuto_{0};
    FanCurve             fan_{};
    DegC                 heatsink_{noHeatsinkReading};
    std::int32_t         voltageRaw_{0};
    std::int32_t         currentRaw_{0};
    std::uint32_t        inputCounts_{0};
    bool                 cc_{false};
    bool                 cv_{false};
    std::uint16_t        rpm_{0};
    std::uint8_t         faults_{0};
    TimePoint            lastTemperature_;
    TimePoint            lastHost_;
    TimePoint            lastVoltage_;
    TimePoint            lastCurrent_;
};

}   // namespace App
