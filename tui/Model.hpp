#pragma once
// What psu302_tui knows about the channel, and the text it turns that into - without a screen or a
// socket, so the host tests (tests/tui_model_test.cpp) can drive it: the reports as they come, the
// state of the link, the commands typed in (exact decimal parsing, no floating point on the way to
// the wire), and the lines `--dump` prints.
//
// The board is the truth: everything shown is what it reported last. Nothing is assumed from what
// was sent - a command shows only as "last sent" and its Ack.
#include "app/Protocol.hpp"

#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace Tui {

using Clock     = std::chrono::steady_clock;
using TimePoint = Clock::time_point;

/// The board sends a Status every second unasked; this long without one and it is not there.
inline constexpr auto silence = std::chrono::seconds{3};

/// How far the link got. `missing`: the socket (or device) is not there - no printer runs for this
/// tree's psu302 target. `refused`: it is there, nobody accepts (a printer that is gone left it).
/// `waiting`: connected, the first Status not there yet. `silent`: connected, but no Status for
/// Silence (the board is halted, resets, or runs another firmware). `live`: Statuses arrive.
enum class LinkState { missing, refused, waiting, silent, live };

constexpr std::string_view name(LinkState s) {
    switch(s) {
    case LinkState::missing: return "missing";
    case LinkState::refused: return "refused";
    case LinkState::waiting: return "waiting";
    case LinkState::silent:  return "silent";
    case LinkState::live:    return "live";
    }
    return "?";
}

constexpr std::string_view name(Protocol::Ack::Code c) {
    switch(c) {
    case Protocol::Ack::Code::ok:         return "ok";
    case Protocol::Ack::Code::refused:    return "refused";
    case Protocol::Ack::Code::flashError: return "flashError";
    case Protocol::Ack::Code::badValue:   return "badValue";
    }
    return "?";
}

/// The Fault bits as words; "none" without any.
inline std::string faultText(std::uint8_t bits) {
    struct Bit {
        Protocol::Fault  fault;
        std::string_view text;
    };

    static constexpr Bit faultBits[]{
      {Protocol::Fault::overTemperature,   "OVER TEMPERATURE (output off)"},
      {  Protocol::Fault::sensorMissing, "no heatsink sensor (output off)"},
      {       Protocol::Fault::adcStale,                  "an ADC stopped"},
      {       Protocol::Fault::linkLost,    "host went quiet (output off)"},
      {       Protocol::Fault::inputLow,       "input failed (output off)"},
    };
    std::string text;
    for(auto const& [fault, what] : faultBits) {
        if((bits & static_cast<std::uint8_t>(fault)) != 0) {
            if(!text.empty()) { text += ", "; }
            text += what;
        }
    }
    // bits this Protocol.hpp does not name
    if((unsigned{bits} & 0xF0U) != 0) {
        if(!text.empty()) { text += ", "; }
        text += "unknown bits";
    }
    return text.empty() ? std::string{"none"} : text;
}

/// A value in millionths (uV, uA) as a decimal with `decimals` places (0 .. 6), rounded half away
/// from zero: formatMicro(12'345'678, 3) is "12.346".
inline std::string formatMicro(std::int64_t micro,
                               int          decimals) {
    std::int64_t scale = 1;
    for(int i = decimals; i < 6; ++i) { scale *= 10; }
    bool const   negative  = micro < 0;
    std::int64_t magnitude = negative ? -micro : micro;
    magnitude              = (magnitude + scale / 2) / scale;   // in units of the last place
    std::int64_t places    = 1;
    for(int i = 0; i < decimals; ++i) { places *= 10; }
    char buffer[32];
    if(decimals == 0) {
        std::snprintf(buffer,
                      sizeof(buffer),
                      "%s%lld",
                      negative ? "-" : "",
                      static_cast<long long>(magnitude));
    } else {
        std::snprintf(buffer,
                      sizeof(buffer),
                      "%s%lld.%0*lld",
                      negative && magnitude != 0 ? "-" : "",
                      static_cast<long long>(magnitude / places),
                      decimals,
                      static_cast<long long>(magnitude % places));
    }
    return buffer;
}

/// "12.5" -> 12'500'000: a non-negative decimal with up to six places, exactly, in millionths.
/// Nothing else - no sign, no exponent, no unit - and not above `max`.
inline std::optional<std::int32_t> parseMicro(std::string_view text,
                                              std::int32_t     max) {
    while(!text.empty() && text.front() == ' ') { text.remove_prefix(1); }
    while(!text.empty() && text.back() == ' ') { text.remove_suffix(1); }
    auto const dot   = text.find('.');
    auto const whole = text.substr(0, dot);
    auto const frac  = dot == std::string_view::npos ? std::string_view{} : text.substr(dot + 1);
    if((whole.empty() && frac.empty()) || frac.size() > 6 || whole.size() > 9) {
        return std::nullopt;
    }
    std::int64_t value = 0;
    for(auto const c : whole) {
        if(c < '0' || c > '9') { return std::nullopt; }
        value = value * 10 + (c - '0');
    }
    std::int64_t fraction = 0;
    for(std::size_t i = 0; i < 6; ++i) {
        char const c = i < frac.size() ? frac[i] : '0';
        if(c < '0' || c > '9') { return std::nullopt; }
        fraction = fraction * 10 + (c - '0');
    }
    value = value * 1'000'000 + fraction;
    if(value > max) { return std::nullopt; }
    return static_cast<std::int32_t>(value);
}

inline std::optional<std::int32_t> parseInt(std::string_view text) {
    while(!text.empty() && text.front() == ' ') { text.remove_prefix(1); }
    while(!text.empty() && text.back() == ' ') { text.remove_suffix(1); }
    std::int32_t value{};
    auto const [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if(ec != std::errc{} || end != text.data() + text.size()) { return std::nullopt; }
    return value;
}

using Parsed = std::expected<Protocol::Command, std::string>;

/// A voltage setpoint in volts; the current setpoint stays what the board reported (SetOutput
/// carries both).
inline Parsed parseVolts(std::string_view                       text,
                         std::optional<Protocol::Status> const& last) {
    if(!last) {
        return std::unexpected{"no Status from the board yet: the current setpoint is not known"};
    }
    auto const uv = parseMicro(text, Protocol::Limits::maxMicrovolts);
    if(!uv) { return std::unexpected{"volts: 0 .. 32, up to six decimals"}; }
    return Protocol::SetOutput{*uv, last->setMicroamps};
}

inline Parsed parseAmps(std::string_view                       text,
                        std::optional<Protocol::Status> const& last) {
    if(!last) {
        return std::unexpected{"no Status from the board yet: the voltage setpoint is not known"};
    }
    auto const ua = parseMicro(text, Protocol::Limits::maxMicroamps);
    if(!ua) { return std::unexpected{"amps: 0 .. 5, up to six decimals"}; }
    return Protocol::SetOutput{last->setMicrovolts, *ua};
}

/// "12,0.5" or "12 0.5": both setpoints at once.
inline Parsed parseSetpoints(std::string_view text) {
    auto const split = text.find_first_of(", ");
    if(split == std::string_view::npos) { return std::unexpected{"set: VOLTS,AMPS"}; }
    auto const uv = parseMicro(text.substr(0, split), Protocol::Limits::maxMicrovolts);
    auto const ua = parseMicro(text.substr(split + 1), Protocol::Limits::maxMicroamps);
    if(!uv || !ua) { return std::unexpected{"set: VOLTS,AMPS (0 .. 32 V, 0 .. 5 A)"}; }
    return Protocol::SetOutput{*uv, *ua};
}

/// "auto" (or "a"), or a fixed duty in per mille.
inline Parsed parseFan(std::string_view text) {
    while(!text.empty() && text.front() == ' ') { text.remove_prefix(1); }
    while(!text.empty() && text.back() == ' ') { text.remove_suffix(1); }
    if(text == "auto" || text == "a") { return Protocol::SetFan{Protocol::SetFan::automatic}; }
    auto const permille = parseInt(text);
    if(!permille || *permille < 0 || *permille > 1000) {
        return std::unexpected{"fan: auto, or 0 .. 1000 per mille"};
    }
    return Protocol::SetFan{static_cast<std::int16_t>(*permille)};
}

/// Five factors in ppm (vOut iOut vRead iRead vIn), by spaces or commas; each 900000 .. 1100000
/// (Scaling::plausible - the board refuses anything else as badValue).
inline Parsed parseCalibration(std::string_view text) {
    std::int32_t values[5]{};
    std::size_t  n = 0;
    while(true) {
        auto const start = text.find_first_not_of(", ");
        if(start == std::string_view::npos) { break; }
        text.remove_prefix(start);
        auto const end   = text.find_first_of(", ");
        auto const value = parseInt(text.substr(0, end));
        if(!value || n == 5) { return std::unexpected{"calibration: five whole numbers in ppm"}; }
        values[n++] = *value;
        if(end == std::string_view::npos) { break; }
        text.remove_prefix(end);
    }
    if(n != 5) { return std::unexpected{"calibration: five whole numbers in ppm"}; }
    App::Scaling::Calibration const cal{values[0], values[1], values[2], values[3], values[4]};
    if(!App::Scaling::plausible(cal)) {
        return std::unexpected{"calibration: each factor 900000 .. 1100000 ppm"};
    }
    return Protocol::SetCalibration{cal};
}

/// The calibration as parseCalibration reads it.
inline std::string calibrationText(App::Scaling::Calibration const& c) {
    return std::to_string(c.vOutPpm) + " " + std::to_string(c.iOutPpm) + " "
         + std::to_string(c.vReadPpm) + " " + std::to_string(c.iReadPpm) + " "
         + std::to_string(c.vInPpm);
}

/// One `--dump` command word: on, off, get, store, set=V,A, volts=V, amps=A, fan=auto|N,
/// cal=a,b,c,d,e.
inline Parsed parseDumpCommand(std::string_view                       arg,
                               std::optional<Protocol::Status> const& last) {
    auto const value = [&](std::string_view key) -> std::optional<std::string_view> {
        if(arg.size() > key.size() && arg.starts_with(key) && arg[key.size()] == '=') {
            return arg.substr(key.size() + 1);
        }
        return std::nullopt;
    };
    if(arg == "on") { return Protocol::SetEnabled{true}; }
    if(arg == "off") { return Protocol::SetEnabled{false}; }
    if(arg == "get") { return Protocol::Get{}; }
    if(arg == "store") { return Protocol::StoreCalibration{}; }
    if(auto v = value("set")) { return parseSetpoints(*v); }
    if(auto v = value("volts")) { return parseVolts(*v, last); }
    if(auto v = value("amps")) { return parseAmps(*v, last); }
    if(auto v = value("fan")) { return parseFan(*v); }
    if(auto v = value("cal")) { return parseCalibration(*v); }
    return std::unexpected{"unknown: " + std::string{arg}
                           + " (on, off, get, store, set=V,A, volts=V, amps=A, fan=auto|N, "
                             "cal=a,b,c,d,e, seconds=N, socket=PATH)"};
}

/// What a command was, for "last sent".
inline std::string describe(Protocol::Command const& c) {
    struct V {
        std::string operator()(Protocol::SetOutput const& s) const {
            return "set " + formatMicro(s.microvolts, 4) + " V, " + formatMicro(s.microamps, 4)
                 + " A";
        }

        std::string operator()(Protocol::SetEnabled const& s) const {
            return s.on ? "output on" : "output off";
        }

        std::string operator()(Protocol::SetFan const& s) const {
            return s.permille == Protocol::SetFan::automatic
                   ? std::string{"fan auto"}
                   : "fan " + std::to_string(s.permille) + " permille";
        }

        std::string operator()(Protocol::SetCalibration const& s) const {
            return "calibration " + calibrationText(s.cal);
        }

        std::string operator()(Protocol::StoreCalibration const&) const {
            return "store calibration";
        }

        std::string operator()(Protocol::Get const&) const { return "get"; }
    };

    return std::visit(V{}, c);
}

/// The `--dump` line of a report: `word key=value ...`, one per report, for scripts.
inline std::string dumpLine(Protocol::Report const& r) {
    char buffer[320];
    if(auto const* s = std::get_if<Protocol::Status>(&r)) {
        std::snprintf(buffer,
                      sizeof(buffer),
                      "status out=%d cc=%d cv=%d uV=%d uA=%d setUv=%d setUa=%d inMv=%d "
                      "heatsink=%s fanPermille=%u fanRpm=%u faults=0x%02x",
                      int{s->outputOn},
                      int{s->constantCurrent},
                      int{s->constantVoltage},
                      s->measuredMicrovolts,
                      s->measuredMicroamps,
                      s->setMicrovolts,
                      s->setMicroamps,
                      s->inputMillivolts,
                      s->heatsinkCelsius == Protocol::Status::unknown
                        ? "unknown"
                        : std::to_string(s->heatsinkCelsius).c_str(),
                      unsigned{s->fanPermille},
                      unsigned{s->fanRpm},
                      unsigned{s->faults});
    } else if(auto const* c = std::get_if<Protocol::CalibrationReport>(&r)) {
        std::snprintf(buffer,
                      sizeof(buffer),
                      "calibration vOut=%d iOut=%d vRead=%d iRead=%d vIn=%d stored=%d",
                      c->cal.vOutPpm,
                      c->cal.iOutPpm,
                      c->cal.vReadPpm,
                      c->cal.iReadPpm,
                      c->cal.vInPpm,
                      int{c->stored});
    } else {
        auto const code = name(std::get<Protocol::Ack>(r).code);
        std::snprintf(buffer,
                      sizeof(buffer),
                      "ack code=%.*s",
                      static_cast<int>(code.size()),
                      code.data());
    }
    return buffer;
}

/// What the board reported last, and when.
struct Model {
    std::optional<Protocol::Status>            status;
    TimePoint                                  statusAt{};
    std::optional<Protocol::CalibrationReport> calibration;
    std::optional<Protocol::Ack>               ack;
    /// The board's answer to the last command that has one: an Ack, or the CalibrationReport that
    /// answers a new or stored calibration.
    std::string   answer;
    bool          answerOk{true};
    TimePoint     answerAt{};
    std::uint32_t reports{};
    TimePoint     connectedAt{};

    void apply(Protocol::Report const& r,
               TimePoint               now) {
        ++reports;
        if(auto const* s = std::get_if<Protocol::Status>(&r)) {
            status   = *s;
            statusAt = now;
        } else if(auto const* c = std::get_if<Protocol::CalibrationReport>(&r)) {
            calibration = *c;
            answer      = c->stored ? "calibration, stored" : "calibration, not stored";
            answerOk    = true;
            answerAt    = now;
        } else if(auto const* a = std::get_if<Protocol::Ack>(&r)) {
            ack      = *a;
            answer   = std::string{name(a->code)};
            answerOk = a->code == Protocol::Ack::Code::ok;
            answerAt = now;
        }
    }

    /// The link went down: nothing of it holds any more (the board may come back reset, with the
    /// calibration from flash).
    void forget() { *this = Model{}; }

    /// The link (re)opened: from now on Silence without a Status is `silent`.
    void connected(TimePoint now) {
        forget();
        connectedAt = now;
    }

    [[nodiscard]] bool fresh(TimePoint now) const { return status && now - statusAt < silence; }

    /// `notOpen`: why the transport has no connection (missing, refused), nullopt while it has one.
    [[nodiscard]] LinkState link(std::optional<LinkState> notOpen,
                                 TimePoint                now) const {
        if(notOpen) { return *notOpen; }
        if(fresh(now)) { return LinkState::live; }
        return !status && now - connectedAt < silence ? LinkState::waiting : LinkState::silent;
    }
};

}   // namespace Tui
