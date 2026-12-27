#pragma once
// From physical units to the converters' codes and back, with the board's calibration. All in
// integers (microvolts, microamps, parts per million): exact, the same on the host and the target.
//
// The signal chain (EAGLE schematic, old_bare/208_linear_powersupply):
// - reference: LTC6652-4.096 (IC6) feeds both LTC2641 REF pins and both LTC2401 FSSET pins.
// - voltage: the sense amplifier is an LT5400-8 matched-resistor difference amplifier (R18) with
//   gain 1/9: V_SENSE = Vout / 9. The DAC sets V_SENSE's target, the ADC reads V_SENSE.
// - current: shunt R46 0.05 ohm, gain 9 (R17, LT5400-8): I_SENSE = 0.45 V/A x Iout.
// - full scale: Vout 4.096 V x 9 = 36.864 V; Iout 4.096 V / 0.45 V/A = 9.1022 A.
// The formulas and the calibration factors are the ones the board's PC tool used
// (old_bare/104_psucontrol mainwindow.cpp: vdac = V / (4.096*9 / 2^18) * v_out_cali, vout =
// raw28 / 2^28 * 4.096 * 9 / v_read_cali, and the same for current with x 20/9).
#include <algorithm>
#include <cstdint>

namespace App::Scaling {

inline constexpr std::int64_t referenceMicrovolts = 4'096'000;   // LTC6652-4.096
inline constexpr std::int64_t code18Max           = (std::int64_t{1} << 18) - 1;

// The conversions as exact fractions, so that each needs one rounding and code -> value -> code
// comes back exactly:
//   voltage: full scale 4.096 V x 9 = 36.864 V over 2^18 codes or 2^28 ADC counts;
//            36'864'000 uV / 2^18 = 1125 / 8 uV a code, / 2^28 = 1125 / 8192 uV a count
//   current: full scale 4.096 V x 20/9 = 9.1022 A; 81'920'000/9 uA / 2^18 = 625/18 uA a code,
//            / 2^28 = 1250 / 36864 uA a count
inline constexpr std::int64_t voltPerCodeNum = 1125, voltPerCodeDen = 8;
inline constexpr std::int64_t ampPerCodeNum = 625, ampPerCodeDen = 18;
inline constexpr std::int64_t voltPerCountNum = 1125, voltPerCountDen = 8192;
inline constexpr std::int64_t ampPerCountNum = 1250, ampPerCountDen = 36864;

/// The calibration factors, in parts per million (1'000'000 = 1.0). Defaults: what the board was
/// calibrated to with its PC tool.
struct Calibration {
    std::int32_t   vOutPpm  = 999'330;     // setpoint voltage
    std::int32_t   iOutPpm  = 998'930;     // setpoint current
    std::int32_t   vReadPpm = 999'290;     // measured voltage
    std::int32_t   iReadPpm = 998'950;     // measured current
    std::int32_t   vInPpm   = 1'005'731;   // unregulated input (see inputMillivolts)
    constexpr bool operator==(Calibration const&) const = default;
};

constexpr bool plausible(Calibration const& c) {
    auto const ok = [](std::int32_t ppm) { return ppm >= 900'000 && ppm <= 1'100'000; };
    return ok(c.vOutPpm) && ok(c.iOutPpm) && ok(c.vReadPpm) && ok(c.iReadPpm) && ok(c.vInPpm);
}

constexpr std::int64_t roundDiv(std::int64_t num,
                                std::int64_t den) {
    return num >= 0 ? (num + den / 2) / den : -((-num + den / 2) / den);
}

constexpr std::uint32_t clampCode(std::int64_t code) {
    return static_cast<std::uint32_t>(std::clamp<std::int64_t>(code, 0, code18Max));
}

/// The 18-bit DAC code for a voltage setpoint, clamped to the code range.
constexpr std::uint32_t voltageCode(std::int64_t       microvolts,
                                    Calibration const& c) {
    return clampCode(roundDiv(microvolts * voltPerCodeDen * c.vOutPpm, voltPerCodeNum * 1'000'000));
}

/// The 18-bit DAC code for a current setpoint, clamped to the code range.
constexpr std::uint32_t currentCode(std::int64_t       microamps,
                                    Calibration const& c) {
    return clampCode(roundDiv(microamps * ampPerCodeDen * c.iOutPpm, ampPerCodeNum * 1'000'000));
}

/// What a voltage code sets (the inverse of voltageCode, for the status report).
constexpr std::int64_t voltageOfCode(std::uint32_t      code18,
                                     Calibration const& c) {
    return roundDiv(std::int64_t{code18} * voltPerCodeNum * 1'000'000, voltPerCodeDen * c.vOutPpm);
}

constexpr std::int64_t currentOfCode(std::uint32_t      code18,
                                     Calibration const& c) {
    return roundDiv(std::int64_t{code18} * ampPerCodeNum * 1'000'000, ampPerCodeDen * c.iOutPpm);
}

/// The measured output voltage from a signed LTC2401 result scaled to 28 bits (2^28 = full scale).
constexpr std::int64_t measuredMicrovolts(std::int64_t       raw28,
                                          Calibration const& c) {
    return roundDiv(raw28 * voltPerCountNum * 1'000'000, voltPerCountDen * c.vReadPpm);
}

constexpr std::int64_t measuredMicroamps(std::int64_t       raw28,
                                         Calibration const& c) {
    return roundDiv(raw28 * ampPerCountNum * 1'000'000, ampPerCountDen * c.iReadPpm);
}

/// The unregulated input from ADC1 counts: 3.3 V / 4096 a count at the pin, x (100k + 4.7k) / 4.7k
/// (R8, R9). The PC tool multiplied by 100k / 4.7k (21.28 instead of the divider's 22.28) and by a
/// factor of 1.053 that mostly made up for it; with the true ratio the same reading needs
/// 1.053 x 21.2766 / 22.2766 = 1.005731, the default.
constexpr std::int64_t inputMillivolts(std::uint32_t      counts,
                                       Calibration const& c) {
    constexpr std::int64_t vrefMillivolts = 3'300;
    auto const             atPin = std::int64_t{counts} * vrefMillivolts * 1'000'000 / 4096;   // nV
    return roundDiv(roundDiv(atPin * 104'700, 4'700) * c.vInPpm / 1'000'000, 1'000'000);
}

}   // namespace App::Scaling
