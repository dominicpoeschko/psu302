#pragma once
// What goes between the PSU channel and a host, on USART1 (the DEBUG header X3, 115200 8N1) and on
// uc_log's "control" duplex channel over the probe: aglio-serialised variants in aglio::Packager
// frames (start word, length, CRC-16), as water_mix does. Shared by the firmware and the host
// tools - nothing but the standard library, Scaling.hpp and aglio in here. Setpoints and readings
// are physical units, scaled and calibrated on the board.
#include "Scaling.hpp"

#include <aglio/packager.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <variant>

namespace Protocol {

// host -> PSU

/// The setpoints: the voltage the output regulates to and the current it limits at. Clamped to
/// the channel's rating (Limits).
struct SetOutput {
    std::int32_t microvolts;
    std::int32_t microamps;
};

/// The output relay (and with it the sense relay) on or off.
struct SetEnabled {
    bool on;
};

/// The fan: Automatic follows the heatsink temperature (FanCurve), anything else is fixed
/// per mille.
struct SetFan {
    static constexpr std::int16_t automatic = -1;
    std::int16_t                  permille;
};

/// New calibration factors, used at once; StoreCalibration writes them to flash.
struct SetCalibration {
    App::Scaling::Calibration cal;
};

/// Write the calibration in use to flash. Refused while the output is on: an erase stalls the
/// processor (and the DAC updates) for up to 2 s.
struct StoreCalibration {};

/// A Status (and the calibration) at once; the status also comes unasked every Report period.
struct Get {};

using Command = std::variant<SetOutput, SetEnabled, SetFan, SetCalibration, StoreCalibration, Get>;

// PSU -> host

enum class Fault : std::uint8_t {
    none            = 0,
    overTemperature = 1U << 0,   // heatsink above the limit: output switched off
    sensorMissing   = 1U << 1,   // no heatsink temperature: output switched off
    adcStale        = 1U << 2,   // an LTC2401 stopped converting
    linkLost        = 1U << 3,   // the host went quiet with the output on (if the timeout is set)
    inputLow = 1U << 4,   // the input fell below Controller::InputFailMillivolts with the output on
};

struct Status {
    std::int32_t  measuredMicrovolts;
    std::int32_t  measuredMicroamps;
    std::int32_t  inputMillivolts;
    std::int32_t  setMicrovolts;   // what the DAC codes set, after clamping and calibration
    std::int32_t  setMicroamps;
    std::int16_t  heatsinkCelsius;   // Status::Unknown if there is no reading
    std::uint16_t fanRpm;
    std::uint16_t fanPermille;
    bool          outputOn;
    bool          constantCurrent;   // the current loop is in control (LT6700 CC)
    bool          constantVoltage;   // the voltage loop is in control (LT6700 CV)
    std::uint8_t  faults;            // Fault bits

    static constexpr std::int16_t unknown = -32768;
};

struct CalibrationReport {
    App::Scaling::Calibration cal;
    bool                      stored;   // equals what is in flash
};

/// The answer to a command that did something or could not.
struct Ack {
    enum class Code : std::uint8_t { ok, refused, flashError, badValue };
    Code code;
};

using Report = std::variant<Status, CalibrationReport, Ack>;

// framing

/// CRC-16/CCITT-FALSE, as water_mix: in software on both sides so they cannot disagree.
struct Crc {
    using type = std::uint16_t;

    static constexpr type calc(std::span<std::byte const> data) {
        std::uint32_t crc = 0xFFFF;
        for(auto const byte : data) {
            crc ^= static_cast<std::uint32_t>(byte) << 8U;
            for(int bit = 0; bit < 8; ++bit) {
                crc = ((crc & 0x8000U) != 0 ? (crc << 1U) ^ 0x1021U : crc << 1U) & 0xFFFFU;
            }
        }
        return static_cast<type>(crc);
    }
};

struct PackagerConfig {
    using Crc                                   = Protocol::Crc;
    using Size_t                                = std::uint8_t;
    static constexpr std::uint16_t packageStart = 0x3302;
    static constexpr Size_t        maxSize      = 64;
};

using Packager = aglio::Packager<PackagerConfig>;

/// The channel's rating (the schematic's "0-32V DC 0-5A"): setpoints are clamped to it.
struct Limits {
    static constexpr std::int32_t maxMicrovolts = 32'000'000;
    static constexpr std::int32_t maxMicroamps  = 5'000'000;
};

}   // namespace Protocol
