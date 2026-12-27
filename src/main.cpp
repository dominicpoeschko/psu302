// psu302: the firmware of the 302 PSU channel module (STM32F413RG) on Kvasir.
//
// The analog loop regulates; this sets its targets and watches it. Every 20 us (TIM13) both
// LTC2641 DACs get the next code of the 18-bit setpoint's dither pattern; the LTC2401 ADCs are read
// whenever a conversion is ready (every 160 ms), the heatsink sensor and the unregulated input once
// a second. The decisions - setpoints, output relay, fan, faults, calibration - are App::Controller
// (src/app/, host-tested); a host talks to it with app/Protocol.hpp over USART1 (DEBUG header) or
// over the probe (uc_log's duplex channel "control").
#include "HWConfig.hpp"
//
#include "CalStore.hpp"
#include "Hardware.hpp"
#include "Link.hpp"
#include "app/Controller.hpp"
#include "app/Dither.hpp"
#include "app/RelaySequencer.hpp"
#include "app/SetpointRamp.hpp"

#include <array>
#include <atomic>
#include <chip/Exti.hpp>
#include <chrono>
#include <kvasir/Devices/SPI/chips/Ltc2400.hpp>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/Standard.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <string_view>

namespace {
namespace Ltc2400 = Kvasir::SPI::Ltc2400;
namespace Ltc2641 = Kvasir::SPI::Ltc2641;

// the DAC dither (TIM13, 50 kHz, the highest priority)

unsigned ditherPhase = 0;

// Both DACs in parallel (SPI2 and SPI3): CS low, one 16-bit frame each, wait until both frames have
// left the shift registers (TXE, then BSY = 0: RM0430 29.3.10 - an early CS rise cuts the frame
// and the LTC2641 takes a corrupt word), CS high: the rising edge loads the code (LTC2641 data
// sheet, Serial Interface). ~1 us of the 20 us.
void onDitherTick() {
    std::uint16_t const v = Ltc2641::frame<16>(
      App::Dither::phaseCode(HW::voltageCode18.load(std::memory_order_relaxed), ditherPhase));
    std::uint16_t const i = Ltc2641::frame<16>(
      App::Dither::phaseCode(HW::currentCode18.load(std::memory_order_relaxed), ditherPhase));
    ditherPhase = (ditherPhase + 1) & 3U;
    apply(clear(HW::Board::VDacCs{}));
    apply(clear(HW::Board::IDacCs{}));
    HW::VDacBus::send(v);
    HW::IDacBus::send(i);
    HW::VDacBus::waitIdle();
    HW::IDacBus::waitIdle();
    apply(set(HW::Board::VDacCs{}));
    apply(set(HW::Board::IDacCs{}));
}

using DitherTick = Kvasir::Timer::Tick<HW::ClockTree, 13, 50'000, &onDitherTick, 0>;

// the fan tach (EXTI4)

std::atomic<std::uint32_t> tachLast{0};
std::atomic<std::uint32_t> tachPeriod{0};
std::atomic<std::uint32_t> tachEdges{0};

void onTach() {
    std::uint32_t const now = HW::Micros::read();
    tachPeriod.store(now - tachLast.load(std::memory_order_relaxed), std::memory_order_relaxed);
    tachLast.store(now, std::memory_order_relaxed);
    tachEdges.store(tachEdges.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
}

using FanTach = Kvasir::Exti::Line<HW::Board::FanSense, Kvasir::Exti::Edge::rising, &onTach>;

// the ADCs

// The LTC2401 protocol with external SCK (kvasir_devices SPI/chips/Ltc2400.hpp has the details):
// CS low, after t1 = 150 ns SDO says whether a conversion waits; low = 32 bits to clock out. The
// 32nd falling edge starts the next conversion, so SDO is high again after the frame - a MISO
// still low means no part.
template<typename Bus,
         typename Cs,
         typename Sdo>
std::optional<std::int32_t> readAdc(std::string_view which) {
    apply(clear(Cs{}));
    bool busy = false;
    for(int n = 0; n < 8; ++n) { busy = apply(read(Sdo{})); }   // >= 150 ns at 100 MHz
    if(busy) {
        apply(set(Cs{}));
        return std::nullopt;
    }
    std::uint32_t word = 0;
    for(int n = 0; n < 4; ++n) { word = (word << 8) | Bus::transfer(0xFF); }
    // transfer() returns on RXNE, before the 32nd falling SCK edge; SDO is valid tKQ <= 200 ns
    // after that edge (data sheet timing table). Read it too early and a good frame is refused
    // (05_spi_adc, 2026-10-06: about every other frame).
    Bus::waitIdle();
    bool sdoHigh = false;
    for(int n = 0; n < 16; ++n) { sdoHigh = apply(read(Sdo{})); }   // >= 200 ns at 100 MHz
    apply(set(Cs{}));
    auto const d = Ltc2400::decode(word);
    if(!sdoHigh || d.kind != Ltc2400::Decoded::Kind::ok) {
        UC_LOG_W("{} ADC: word {:#010x} refused ({}, SDO after the frame {})",
                 which,
                 word,
                 d.kind,
                 sdoHigh);
        return std::nullopt;
    }
    return d.sample.counts;   // 2^28 = the 4.096 V reference, as App::Scaling counts
}

// the heatsink sensor (TC74 on I2C3)

// The schematic says TC74A1 (0x49); the board's first firmware read 0x48. The one that answers at
// boot is used.
std::uint8_t tc74Address = 0;

std::optional<std::int16_t> readTemperature() {
    if(tc74Address == 0) {
        for(std::uint8_t a : {std::uint8_t{0x49}, std::uint8_t{0x48}}) {
            std::array<std::byte, 1> t{};
            if(HW::TempBus::readRegister(a, std::byte{0x00}, t) == Kvasir::I2c::Result::ok) {
                tc74Address = a;
                UC_LOG_I("TC74 answers at {:#04x}", a);
                break;
            }
        }
        if(tc74Address == 0) { return std::nullopt; }
    }
    // RTR (command 0x00): the temperature, a two's complement byte in degC (TC74 data sheet
    // Table 4-4).
    std::array<std::byte, 1> t{};
    if(HW::TempBus::readRegister(tc74Address, std::byte{0x00}, t) != Kvasir::I2c::Result::ok) {
        return std::nullopt;
    }
    return static_cast<std::int16_t>(static_cast<std::int8_t>(t[0]));
}

// the relays

void driveCoil(App::Coil c) {
    // all off first, then the one: never two coils at once
    apply(clear(HW::Board::RelayPowerSet{}));
    apply(clear(HW::Board::RelayPowerReset{}));
    apply(clear(HW::Board::RelaySignalSet{}));
    apply(clear(HW::Board::RelaySignalReset{}));
    switch(c) {
    case App::Coil::powerSet:    apply(set(HW::Board::RelayPowerSet{})); break;
    case App::Coil::powerReset:  apply(set(HW::Board::RelayPowerReset{})); break;
    case App::Coil::signalSet:   apply(set(HW::Board::RelaySignalSet{})); break;
    case App::Coil::signalReset: apply(set(HW::Board::RelaySignalReset{})); break;
    case App::Coil::none:        break;
    }
}

}   // namespace

namespace HW {
// main() has run: the DAC buses are up (their init ran before main). Before it a DAC write would wait for a SPI that
// is not clocked yet - the waits are unbounded under the image's register wait policy.
inline bool volatile dacsUp = false;

// The safe state (Hook::SafeState; Hooks.hpp allows a bounded busy wait on the part's own registers): both setpoints
// to 0 (the output goes to 0 V / 0 A whatever the relay does) and a >= 20 ms pulse on the output relay's reset coil
// (RelaySequencer.hpp: Pulse). It runs on every fatal path, at least twice (the image's fatal start below, the
// dispatch, the fault handler's clean-up): the pulse once per boot, the setpoints every time.
struct PsuSafeState {
    static inline bool volatile pulsed = false;

    static void safeState() {
        if(dacsUp) {
            for(int n = 0; n < 4; ++n) { onDitherCodeZero(); }
        }
        apply(clear(Board::RelayPowerSet{}));
        if(pulsed) { return; }
        pulsed = true;
        apply(set(Board::RelayPowerReset{}));
        for(std::uint32_t n = 0; n < 2'000'000; ++n) {
            asm volatile("nop");
        }   // >= 20 ms at 100 MHz (a loop turn is several cycles)
        apply(clear(Board::RelayPowerReset{}));
    }

    static void onDitherCodeZero() {
        HW::voltageCode18.store(0);
        HW::currentCode18.store(0);
        apply(clear(Board::VDacCs{}));
        apply(clear(Board::IDacCs{}));
        VDacBus::send(0);
        IDacBus::send(0);
        VDacBus::waitIdle();
        IDacBus::waitIdle();
        apply(set(Board::VDacCs{}));
        apply(set(Board::IDacCs{}));
    }

    using Extends = Kvasir::Startup::Extend<Kvasir::Hook::SafeState, &safeState>;
};
}   // namespace HW

// the default clean-up: the image's fatal start (HW::PsuSafeState)
// the fault handler, the stack protector, a boot-loop guard and the boot report (kvasir/Runtime/Standard.hpp)
using Runtime = Kvasir::Runtime::Standard<Clock>;

// Longer than a flash sector erase (2 s, CalStore) at the fastest LSI.
struct WatchdogConfig {
    static constexpr auto overrunTime = std::chrono::milliseconds{3000};
};

using Watchdog = Kvasir::Watchdog<WatchdogConfig>;

// fed while an announced reset waits for the log printer (kvasir/Runtime/AnnouncedReset.hpp)
template<>
struct Kvasir::AnnouncedReset::WatchdogFor<Kvasir::Tag::User> {
    using type = ::Watchdog;
};

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Runtime,
                                         HW::ClockRecovery,
                                         HW::Pins,
                                         HW::VAdcBus,
                                         HW::IAdcBus,
                                         HW::VDacBus,
                                         HW::IDacBus,
                                         HW::TempBus,
                                         HW::Debug,
                                         HW::Vin,
                                         HW::FanPwm,
                                         HW::Micros,
                                         FanTach,
                                         DitherTick,
                                         HW::PsuSafeState>;

// The image's safe state (every Hook::SafeState entry of the list) is what each fatal path does first.
template<>
struct Kvasir::Panic::FatalStartReaction<Kvasir::Tag::User> {
    using type = Kvasir::Startup::SafeStateOf<::Startup>;
};

int main() {
    HW::dacsUp = true;   // the safe state may write the DACs from here on
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    UC_LOG_I("psu302 on {}: clock init {}, SYSCLK {} Hz",
             HW::Board::name,
             Kvasir::Rcc::initResult(),
             HW::ClockTree::sysclkHz);

    App::Controller<Clock::time_point> controller{Clock::now()};
    // A host that goes quiet for 5 s with the output on switches it off (dominic, 2026-10-06): the output can only be
    // switched on by a host, so a crashed PC or TUI or a pulled cable leaves nothing driving a load unattended. The
    // TUI asks for a status every second; a one-shot `psu302ctl on` therefore turns the output off again after 5 s.
    controller.linkTimeout
      = std::chrono::duration_cast<decltype(controller.linkTimeout)>(std::chrono::seconds{5});
    if(auto const cal = CalStore::load()) {
        controller.loadedCalibration(*cal, true);
        UC_LOG_I("calibration from flash: {} {} {} {} {} ppm",
                 cal->vOutPpm,
                 cal->iOutPpm,
                 cal->vReadPpm,
                 cal->iReadPpm,
                 cal->vInPpm);
    } else {
        UC_LOG_W("no calibration in flash: the defaults");
    }

    // A latching relay keeps its state through a reset: put both where "off" says.
    App::RelaySequencer<Clock::time_point> relays{};
    App::SetpointRamp<Clock::time_point>   ramp{};
    relays.unknownState();
    relays.request(false);

    Link<UartTransport<HW::Debug>>         uart{};
    Link<HW::ComBackend::DuplexChannel<0>> probe{};
    Kvasir::Every<Clock>                   adcPoll{std::chrono::milliseconds{10}};
    Kvasir::Every<Clock>                   second{std::chrono::seconds{1}};
    // The unregulated input carries the rectifier's ripple (66 mV rms at 1 A, 2026-10-06). 16 conversions back to back
    // (~0.3 ms) once a second hit the same ripple phase every time - a second is 50 mains periods - and read up to
    // ~50 mV beside the mean. One conversion every 6.25 ms instead: 16 of them span 100 ms, 5 periods at 50 Hz and 6
    // at 60 Hz, so their mean is the input's mean whatever the ripple.
    Kvasir::Every<Clock> vinSample{std::chrono::microseconds{6250}};
    std::uint32_t        vinSum     = 0;
    std::uint32_t        vinCount   = 0;
    std::uint8_t         lastFaults = 0;   // for a log line when they change
    std::uint32_t        lastEdges  = 0;

    Watchdog::arm();
    UC_LOG_I("watchdog: {} to {} us", Watchdog::shortestUs, Watchdog::longestUs);

    auto const serve = [&](auto& link, Clock::time_point now) {
        while(auto command = link.receive()) {
            auto effect = controller.handle(*command, now);
            if(effect.storeCalibration) {
                UC_LOG_I("storing the calibration (the core stalls while the sector erases)");
                Watchdog::feed();
                bool const ok = CalStore::store(controller.calibration());
                Watchdog::feed();
                UC_LOG_I("calibration stored: {}", ok);
                effect.reply = controller.stored(ok);
            }
            if(effect.reply) { link.send(*effect.reply); }
        }
        static_cast<void>(link.flush());
    };

    while(true) {
        Watchdog::feed();
        auto const now = Clock::now();

        serve(uart, now);
        serve(probe, now);

        if(adcPoll.due()) {
            if(auto v = readAdc<HW::VAdcBus, HW::Board::VAdcCs, HW::Board::VAdcSdo>("V")) {
                controller.voltageSample(*v, now);
            }
            if(auto i = readAdc<HW::IAdcBus, HW::Board::IAdcCs, HW::Board::IAdcSdo>("I")) {
                controller.currentSample(*i, now);
            }
            controller.regulation(apply(read(HW::Board::cc{})), apply(read(HW::Board::cv{})));
        }

        if(vinSample.due()) {
            if(auto c = HW::Vin::read()) {
                vinSum += *c;
                ++vinCount;
                controller.inputSample(*c);   // the power-fail check, every conversion
            }
            if(vinCount == 16) {
                controller.inputCounts(vinSum / vinCount);
                vinSum   = 0;
                vinCount = 0;
            }
        }

        if(second.due()) {
            if(auto t = readTemperature()) { controller.temperature(*t, now); }
            std::uint32_t const edges  = tachEdges.load();
            std::uint32_t const period = tachPeriod.load();
            // Intel 4-pin: 2 pulses a revolution, rpm = 60e6 us / (2 x period)
            controller.fanRpm(static_cast<std::uint16_t>(
              edges == lastEdges || period == 0 ? 0 : 30'000'000U / period));
            lastEdges = edges;

            auto const s = controller.status();
            uart.send(Protocol::Report{s});
            probe.send(Protocol::Report{s});
            {
                using namespace sc::literals;
                UC_LOG_I("status: {} {} {} {} {} {} faults {:#04x}",
                         uc_log::metric<"vout_uV"_sc, "uV"_sc, "psu"_sc>(s.measuredMicrovolts),
                         uc_log::metric<"iout_uA"_sc, "uA"_sc, "psu"_sc>(s.measuredMicroamps),
                         uc_log::metric<"vin_mV"_sc, "mV"_sc, "psu"_sc>(s.inputMillivolts),
                         uc_log::metric<"heatsink"_sc, "degC"_sc, "psu"_sc>(s.heatsinkCelsius),
                         uc_log::metric<"fan_rpm"_sc, "rpm"_sc, "psu"_sc>(s.fanRpm),
                         uc_log::metric<"fan"_sc, "permille"_sc, "psu"_sc>(s.fanPermille),
                         s.faults);
            }
            apply(toggle(HW::Board::LedGreen{}));
        }

        controller.update(now);
        if(auto const f = controller.faults(); f != lastFaults) {
            auto const has = [&](Protocol::Fault x) {
                auto const b = static_cast<std::uint8_t>(x);
                return (f & b) != 0 && (lastFaults & b) == 0;
            };
            if(has(Protocol::Fault::linkLost)) {
                UC_LOG_W("link lost: no host message for 5 s with the output on - output off");
            }
            if(has(Protocol::Fault::overTemperature)) {
                UC_LOG_W(
                  "over temperature - output off until the heatsink is below 70 degC and a host "
                  "asks");
            }
            if(has(Protocol::Fault::sensorMissing)) {
                UC_LOG_W("heatsink sensor missing - output off");
            }
            if(has(Protocol::Fault::inputLow)) {
                UC_LOG_W("input below {} mV - output off, the output relay first",
                         decltype(controller)::inputFailMillivolts);
            }
            UC_LOG_I("faults {:#04x} -> {:#04x}", lastFaults, f);
            lastFaults = f;
        }
        if(controller.takePowerFail()) { relays.urgentOff(); }
        relays.request(controller.outputOn());
        driveCoil(relays.update(now));
        // the voltage setpoint only while both relays sit on: 0 while they move (RelaySequencer.hpp)
        // and rising at 1 V/ms, so the regulator does not saturate and overshoot (SetpointRamp.hpp)
        HW::voltageCode18.store(
          ramp.update(relays.setpointLive() ? controller.voltageCode() : 0U, now),
          std::memory_order_relaxed);
        // the current limit too: with only the voltage at 0 the regulator went on feeding a CC load
        // (0.85 A at 0.16 V) and K1 broke that current - X2 kicked to -4 V (2026-10-08, power-fail test)
        HW::currentCode18.store(relays.setpointLive() ? controller.currentCode() : 0U,
                                std::memory_order_relaxed);
        HW::FanPwm::setPermille(controller.fanPermille());
        if(controller.faults() != 0) {
            apply(set(HW::Board::LedRed{}));
        } else {
            apply(clear(HW::Board::LedRed{}));
        }

        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
