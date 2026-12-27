// tui/Model.hpp and host/Frames.hpp: what psu302_tui makes of the reports, the link's state, the
// commands typed in (exact decimals, the limits), the --dump lines; the frame reader with garbage
// and split frames.
#include "Check.hpp"
#include "Frames.hpp"
#include "Model.hpp"

#include <array>
#include <span>

using namespace std::chrono_literals;

namespace {
// a copy: the Parsed is mostly a temporary
template<typename T>
std::optional<T> as(Tui::Parsed const& p) {
    if(!p || !std::holds_alternative<T>(*p)) { return std::nullopt; }
    return std::get<T>(*p);
}

Protocol::Status status(std::int32_t setUv,
                        std::int32_t setUa) {
    Protocol::Status s{};
    s.setMicrovolts = setUv;
    s.setMicroamps  = setUa;
    return s;
}
}   // namespace

int main() {
    Test::testCase("decimals to millionths, exactly");
    {
        constexpr auto max = Protocol::Limits::maxMicrovolts;
        Test::check(Tui::parseMicro("12.5", max) == 12'500'000, "12.5");
        Test::check(Tui::parseMicro("0.000001", max) == 1, "one millionth");
        Test::check(Tui::parseMicro("32", max) == 32'000'000, "the limit itself");
        Test::check(Tui::parseMicro(" 3.3 ", max) == 3'300'000, "spaces around");
        Test::check(Tui::parseMicro(".5", max) == 500'000, ".5");
        Test::check(Tui::parseMicro("7.", max) == 7'000'000, "7.");
        Test::check(!Tui::parseMicro("32.000001", max), "above the limit");
        Test::check(!Tui::parseMicro("-1", max), "negative");
        Test::check(!Tui::parseMicro("1.0000001", max), "seven places");
        Test::check(!Tui::parseMicro("1e3", max), "exponent");
        Test::check(!Tui::parseMicro("", max), "empty");
        Test::check(!Tui::parseMicro(".", max), "a dot");
        Test::check(!Tui::parseMicro("1.2.3", max), "two dots");
        Test::check(!Tui::parseMicro("99999999999", max), "too long to hold");
    }

    Test::testCase("millionths to text, rounded");
    {
        Test::check(Tui::formatMicro(12'345'678, 3) == "12.346", "12.346");
        Test::check(Tui::formatMicro(12'000'000, 4) == "12.0000", "12.0000");
        Test::check(Tui::formatMicro(-5, 6) == "-0.000005", "negative");
        Test::check(Tui::formatMicro(-4, 5) == "0.00000", "no minus zero");
        Test::check(Tui::formatMicro(999'999, 3) == "1.000", "carries");
        Test::check(Tui::formatMicro(1'500'000, 0) == "2", "no places");
    }

    Test::testCase("one setpoint keeps the other one the board reported");
    {
        auto const last = std::optional{status(5'000'000, 250'000)};
        auto const v    = Tui::parseVolts("12", last);
        auto const o    = as<Protocol::SetOutput>(v);
        Test::check(o.has_value() && o->microvolts == 12'000'000 && o->microamps == 250'000,
                    "volts");
        auto const a = Tui::parseAmps("1.25", last);
        auto const p = as<Protocol::SetOutput>(a);
        Test::check(p.has_value() && p->microvolts == 5'000'000 && p->microamps == 1'250'000,
                    "amps");
        Test::check(!Tui::parseVolts("12", std::nullopt), "no status yet: refused");
        Test::check(!Tui::parseAmps("6", last), "above 5 A");
    }

    Test::testCase("both setpoints, the fan, the calibration");
    {
        auto const s = as<Protocol::SetOutput>(Tui::parseSetpoints("12,0.5"));
        Test::check(s.has_value() && s->microvolts == 12'000'000 && s->microamps == 500'000, "set");
        Test::check(as<Protocol::SetOutput>(Tui::parseSetpoints("12 0.5")).has_value(), "space");
        Test::check(!Tui::parseSetpoints("12"), "one value");
        Test::check(!Tui::parseSetpoints("33,1"), "33 V");

        auto const f = as<Protocol::SetFan>(Tui::parseFan("auto"));
        Test::check(f.has_value() && f->permille == Protocol::SetFan::automatic, "fan auto");
        auto const g = as<Protocol::SetFan>(Tui::parseFan("400"));
        Test::check(g.has_value() && g->permille == 400, "fan 400");
        Test::check(!Tui::parseFan("1001") && !Tui::parseFan("-2") && !Tui::parseFan("x"),
                    "fan out of range");

        auto const c = as<Protocol::SetCalibration>(
          Tui::parseCalibration("999330, 998930 999290,998950 1005731"));
        Test::check(c.has_value() && c->cal == App::Scaling::Calibration{}, "the defaults");
        Test::check(Tui::calibrationText(App::Scaling::Calibration{})
                      == "999330 998930 999290 998950 1005731",
                    "and back");
        Test::check(!Tui::parseCalibration("1 2 3 4"), "four");
        Test::check(!Tui::parseCalibration("999330 998930 999290 998950 1005731 1"), "six");
        Test::check(!Tui::parseCalibration("999330 998930 999290 998950 1200000"), "implausible");
    }

    Test::testCase("--dump command words");
    {
        auto const last = std::optional{status(1'000'000, 100'000)};
        auto const on   = as<Protocol::SetEnabled>(Tui::parseDumpCommand("on", last));
        Test::check(on.has_value() && on->on, "on");
        auto const off = as<Protocol::SetEnabled>(Tui::parseDumpCommand("off", last));
        Test::check(off.has_value() && !off->on, "off");
        Test::check(as<Protocol::Get>(Tui::parseDumpCommand("get", last)).has_value(), "get");
        Test::check(
          as<Protocol::StoreCalibration>(Tui::parseDumpCommand("store", last)).has_value(),
          "store");
        auto const v = as<Protocol::SetOutput>(Tui::parseDumpCommand("volts=3.3", last));
        Test::check(v.has_value() && v->microvolts == 3'300'000 && v->microamps == 100'000,
                    "volts=");
        Test::check(as<Protocol::SetFan>(Tui::parseDumpCommand("fan=auto", last)).has_value(),
                    "fan=");
        Test::check(!Tui::parseDumpCommand("volts", last), "volts without a value");
        Test::check(!Tui::parseDumpCommand("voltsx=1", last), "another word");
        Test::check(!Tui::parseDumpCommand("reboot", last), "unknown");
    }

    Test::testCase("faults as words");
    {
        Test::check(Tui::faultText(0) == "none", "none");
        Test::check(Tui::faultText(static_cast<std::uint8_t>(Protocol::Fault::overTemperature)
                                   | static_cast<std::uint8_t>(Protocol::Fault::adcStale))
                      == "OVER TEMPERATURE (output off), an ADC stopped",
                    "two");
        Test::check(Tui::faultText(0x80) == "unknown bits", "a bit Protocol.hpp does not name");
    }

    Test::testCase("--dump lines");
    {
        Protocol::Status s = status(12'000'000, 500'000);
        s.outputOn         = true;
        s.constantVoltage  = true;
        s.heatsinkCelsius  = Protocol::Status::unknown;
        s.faults           = 0x02;
        Test::check(Tui::dumpLine(s)
                      == "status out=1 cc=0 cv=1 uV=0 uA=0 setUv=12000000 setUa=500000 inMv=0 "
                         "heatsink=unknown fanPermille=0 fanRpm=0 faults=0x02",
                    "status");
        Test::check(Tui::dumpLine(Protocol::CalibrationReport{{}, true})
                      == "calibration vOut=999330 iOut=998930 vRead=999290 iRead=998950 "
                         "vIn=1005731 stored=1",
                    "calibration");
        Test::check(Tui::dumpLine(Protocol::Ack{Protocol::Ack::Code::refused})
                      == "ack code=refused",
                    "ack");
        Test::check(Tui::describe(Protocol::SetOutput{12'000'000, 500'000})
                      == "set 12.0000 V, 0.5000 A",
                    "describe");
    }

    Test::testCase("the link: waiting, live, silent, and forgotten on a reconnect");
    {
        Tui::TimePoint const t0{100s};
        Tui::Model           m;
        m.connected(t0);
        Test::check(m.link(std::nullopt, t0 + 1s) == Tui::LinkState::waiting, "waiting");
        Test::check(m.link(std::nullopt, t0 + 4s) == Tui::LinkState::silent, "nothing came");
        Test::check(m.link(Tui::LinkState::missing, t0) == Tui::LinkState::missing, "missing");
        m.apply(status(1, 2), t0 + 4s);
        m.apply(Protocol::CalibrationReport{{}, false}, t0 + 4s);
        Test::check(m.link(std::nullopt, t0 + 5s) == Tui::LinkState::live, "live");
        Test::check(m.link(std::nullopt, t0 + 7s + 1ms) == Tui::LinkState::silent, "went quiet");
        Test::check(m.calibration.has_value() && m.reports == 2, "kept");
        Test::check(m.answer == "calibration, not stored" && m.answerOk,
                    "the answer to a calibration");
        m.apply(Protocol::Ack{Protocol::Ack::Code::refused}, t0 + 5s);
        Test::check(m.answer == "refused" && !m.answerOk && m.ack.has_value(), "a refusal");
        m.connected(t0 + 10s);
        Test::check(!m.status && !m.calibration && m.answer.empty() && m.reports == 0, "forgotten");
    }

    Test::testCase("frames: garbage skipped, a split frame waits, two in one read");
    {
        auto const a = Host::frame(Protocol::Command{Protocol::SetEnabled{true}});
        auto const b = Host::frame(Protocol::Command{Protocol::SetFan{250}});
        Test::check(!a.empty() && !b.empty(), "packed");
        Host::FrameReader<Protocol::Command> reader;
        std::array<std::byte, 3> const noise{std::byte{0x33}, std::byte{0x02}, std::byte{0xFF}};
        reader.append(noise);
        reader.append(std::span{a}.first(2));
        Test::check(!reader.next(), "half a frame");
        reader.append(std::span{a}.subspan(2));
        reader.append(b);
        auto const first  = reader.next();
        auto const second = reader.next();
        Test::check(first && std::holds_alternative<Protocol::SetEnabled>(*first), "the first");
        Test::check(second && std::get_if<Protocol::SetFan>(&*second) != nullptr
                      && std::get<Protocol::SetFan>(*second).permille == 250,
                    "the second");
        Test::check(!reader.next(), "nothing more");
    }

    return Test::finish();
}
