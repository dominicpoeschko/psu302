// Controller.hpp: the safety rules and the commands, with a fake clock.
#include "app/Controller.hpp"

#include "Check.hpp"

#include <chrono>

struct FakeClock {
    using duration   = std::chrono::milliseconds;
    using rep        = duration::rep;
    using period     = duration::period;
    using time_point = std::chrono::time_point<FakeClock, duration>;
};

using T = FakeClock::time_point;
using C = App::Controller<T>;
using namespace std::chrono_literals;

namespace {
Protocol::Ack::Code code(C::Effect const& e) {
    auto const* a = e.reply ? std::get_if<Protocol::Ack>(&*e.reply) : nullptr;
    return a != nullptr ? a->code : Protocol::Ack::Code::badValue;
}

// ADC1 counts for an input voltage (the inverse of Scaling::inputMillivolts)
std::uint32_t inputCounts(std::int64_t mV) {
    return static_cast<std::uint32_t>(mV * 4096 * 4'700 * 1'000'000
                                      / (3'300LL * 104'700 * App::Scaling::Calibration{}.vInPpm));
}

// a healthy second: both ADCs and the sensor deliver, the input at 18 V
void healthy(C&           c,
             T            now,
             std::int16_t celsius = 30) {
    c.inputSample(inputCounts(18'000));
    c.temperature(celsius, now);
    c.voltageSample(1000, now);
    c.currentSample(10, now);
    c.update(now);
}
}   // namespace

int main() {
    T const now{1s};

    Test::testCase("no reading yet: switching on is refused");
    {
        C c{now};
        c.update(now);
        Test::check(code(c.handle(Protocol::SetEnabled{true}, now)) == Protocol::Ack::Code::refused,
                    "refused");
        healthy(c, now);
        Test::check(code(c.handle(Protocol::SetEnabled{true}, now)) == Protocol::Ack::Code::ok,
                    "ok after a reading");
        Test::check(c.outputOn(), "on");
    }

    Test::testCase(
      "over temperature switches off, the fan runs full, back below 70 it may come on again");
    {
        C c{now};
        healthy(c, now);
        c.handle(Protocol::SetEnabled{true}, now);
        healthy(c, now + 1s, 85);
        Test::check(!c.outputOn(), "off at 85");
        Test::check(c.fanPermille() == 1000, "fan full");
        Test::check((c.faults() & static_cast<std::uint8_t>(Protocol::Fault::overTemperature)) != 0,
                    "fault");
        healthy(c, now + 2s, 75);
        Test::check(code(c.handle(Protocol::SetEnabled{true}, now + 2s))
                      == Protocol::Ack::Code::refused,
                    "still refused at 75 (hysteresis)");
        healthy(c, now + 3s, 65);
        Test::check(code(c.handle(Protocol::SetEnabled{true}, now + 3s)) == Protocol::Ack::Code::ok,
                    "ok at 65");
        Test::check(c.outputOn(), "on again");
    }

    Test::testCase("the sensor goes quiet: off after 5 s, status says unknown");
    {
        C c{now};
        healthy(c, now);
        c.handle(Protocol::SetEnabled{true}, now);
        c.voltageSample(1, now + 5s);
        c.currentSample(1, now + 5s);
        c.update(now + 5s);
        Test::check(c.outputOn(), "5 s: still on");
        c.update(now + 5s + 1ms);
        Test::check(!c.outputOn(), "after 5 s: off");
        Test::check(c.status().heatsinkCelsius == Protocol::Status::unknown, "unknown temperature");
    }

    Test::testCase("a stale ADC is reported but does not switch off");
    {
        C c{now};
        healthy(c, now);
        c.handle(Protocol::SetEnabled{true}, now);
        c.temperature(30, now + 2s);
        c.update(now + 2s);
        Test::check((c.faults() & static_cast<std::uint8_t>(Protocol::Fault::adcStale)) != 0,
                    "stale");
        Test::check(c.outputOn(), "still on");
    }

    Test::testCase("link timeout, if set");
    {
        C c{now};
        c.linkTimeout = 3s;
        healthy(c, now);
        c.handle(Protocol::SetEnabled{true}, now);
        healthy(c, now + 2s);
        Test::check(c.outputOn(), "2 s quiet: on");
        healthy(c, now + 4s);
        Test::check(!c.outputOn(), "4 s quiet: off");
        Test::check((c.faults() & static_cast<std::uint8_t>(Protocol::Fault::linkLost)) != 0,
                    "the reason reported");
        healthy(c, now + 60s);
        Test::check((c.faults() & static_cast<std::uint8_t>(Protocol::Fault::linkLost)) != 0,
                    "and still a minute later, for a host that reconnects");
        Test::check(code(c.handle(Protocol::SetEnabled{true}, now + 61s))
                      == Protocol::Ack::Code::ok,
                    "on again");
        healthy(c, now + 61s);
        Test::check(c.outputOn(), "and stays on");
        Test::check((c.faults() & static_cast<std::uint8_t>(Protocol::Fault::linkLost)) == 0,
                    "switching on again clears the reason");
    }

    Test::testCase("setpoints: clamped to the rating, negative refused, codes follow");
    {
        C c{now};
        Test::check(code(c.handle(Protocol::SetOutput{-1, 0}, now))
                      == Protocol::Ack::Code::badValue,
                    "negative");
        c.handle(Protocol::SetOutput{40'000'000, 9'000'000}, now);
        Test::check(c.status().setMicrovolts <= Protocol::Limits::maxMicrovolts + 141,
                    "voltage clamped to 32 V");
        Test::check(c.status().setMicroamps <= Protocol::Limits::maxMicroamps + 35,
                    "current clamped to 5 A");
        c.handle(Protocol::SetOutput{12'000'000, 1'000'000}, now);
        Test::check(c.voltageCode() == App::Scaling::voltageCode(12'000'000, c.calibration()),
                    "voltage code");
    }

    Test::testCase("calibration: implausible refused, store refused while on");
    {
        C c{now};
        healthy(c, now);
        App::Scaling::Calibration bad{};
        bad.iOutPpm = 1;
        Test::check(code(c.handle(Protocol::SetCalibration{bad}, now))
                      == Protocol::Ack::Code::badValue,
                    "implausible");
        Test::check(c.handle(Protocol::StoreCalibration{}, now).storeCalibration,
                    "store asked while off");
        c.handle(Protocol::SetEnabled{true}, now);
        auto const e = c.handle(Protocol::StoreCalibration{}, now);
        Test::check(!e.storeCalibration && code(e) == Protocol::Ack::Code::refused,
                    "refused while on");
    }

    Test::testCase("fan: automatic follows the curve, an override wins, bad values refused");
    {
        C c{now};
        healthy(c, now, 32);
        healthy(c, now, 35);
        Test::check(c.fanPermille() == 500, "curve at 35");
        c.handle(Protocol::SetFan{200}, now);
        Test::check(c.fanPermille() == 200, "override");
        Test::check(code(c.handle(Protocol::SetFan{1001}, now)) == Protocol::Ack::Code::badValue,
                    "1001");
        c.handle(Protocol::SetFan{Protocol::SetFan::automatic}, now);
        Test::check(c.fanPermille() == 500, "back to the curve");
    }
    Test::testCase(
      "input failing: two low conversions in a row switch off, once flagged for the relays");
    {
        C c{now};
        healthy(c, now);
        Test::check(code(c.handle(Protocol::SetEnabled{true}, now)) == Protocol::Ack::Code::ok,
                    "on");
        c.inputSample(inputCounts(13'000));
        c.inputSample(inputCounts(16'000));
        Test::check(c.outputOn() && !c.takePowerFail(),
                    "one low conversion is ripple, not a failure");
        c.inputSample(inputCounts(13'000));
        c.inputSample(inputCounts(13'000));
        Test::check(!c.outputOn(), "off after two");
        Test::check(c.takePowerFail(), "the relays go urgently");
        Test::check(!c.takePowerFail(), "only once");
        c.update(now);
        Test::check((c.faults() & static_cast<std::uint8_t>(Protocol::Fault::inputLow)) != 0,
                    "inputLow");
        c.inputSample(inputCounts(18'000));
        c.update(now + 1s);
        Test::check((c.faults() & static_cast<std::uint8_t>(Protocol::Fault::inputLow)) != 0,
                    "latched while the input is back");
        Test::check(!c.outputOn(), "and the output stays off");
        Test::check(code(c.handle(Protocol::SetEnabled{true}, now + 2s)) == Protocol::Ack::Code::ok,
                    "on again when asked");
        c.update(now + 2s);
        Test::check((c.faults() & static_cast<std::uint8_t>(Protocol::Fault::inputLow)) == 0,
                    "cleared");
    }

    Test::testCase("input low: off stays off without a flag, switching on is refused below 14 V");
    {
        C c{now};
        healthy(c, now);
        c.inputSample(inputCounts(13'000));
        c.inputSample(inputCounts(13'000));
        c.update(now);
        Test::check(!c.takePowerFail() && c.faults() == 0, "nothing to do with the output off");
        c.inputSample(inputCounts(13'800));
        Test::check(code(c.handle(Protocol::SetEnabled{true}, now)) == Protocol::Ack::Code::refused,
                    "refused at 13.8 V");
        c.inputSample(inputCounts(14'200));
        Test::check(code(c.handle(Protocol::SetEnabled{true}, now)) == Protocol::Ack::Code::ok,
                    "ok at 14.2 V");
        C fresh{now};
        fresh.temperature(30, now);
        Test::check(code(fresh.handle(Protocol::SetEnabled{true}, now))
                      == Protocol::Ack::Code::refused,
                    "refused before the first input conversion");
    }

    return Test::finish();
}
