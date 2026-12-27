// 03_fan: Kvasir::Timer::Pwm, Kvasir::Exti::Line and Kvasir::Timer::Counter on the fan header X6 -
// 25 kHz PWM on PB5 (TIM3 CH2), the tach on PB4 (EXTI4, rising edges) timed with TIM2 at 1 MHz.
// The duty steps 0, 300, 600, 1000 per mille every 5 s; each second logs the duty and the speed.
#include "HWConfig.hpp"
//
#include <array>
#include <atomic>
#include <chip/Exti.hpp>
#include <chip/Timer.hpp>
#include <chrono>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>

namespace {
using Micros = Kvasir::Timer::Counter<HW::ClockTree, 2, 1'000'000>;

std::atomic<std::uint32_t> lastEdge{0};
std::atomic<std::uint32_t> lastPeriod{0};   // us between two tach edges, 0 = none yet
std::atomic<std::uint32_t> edges{0};

void onTach() {
    std::uint32_t const now = Micros::read();
    lastPeriod.store(now - lastEdge.load(std::memory_order_relaxed), std::memory_order_relaxed);
    lastEdge.store(now, std::memory_order_relaxed);
    edges.store(edges.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
}
}   // namespace

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;
using FanPwm
  = Kvasir::Timer::Pwm<HW::ClockTree, 3, 2, 25'000, HW::Board::FanPwm, HW::Board::fanPwmAf>;
using FanTach = Kvasir::Exti::Line<HW::Board::FanSense, Kvasir::Exti::Edge::rising, &onTach>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::ClockRecovery,
                                         HW::LedPinConfig,
                                         Micros,
                                         FanPwm,
                                         FanTach>;

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    UC_LOG_I("03_fan: PWM period {} counts (PSC {}), clock init {}",
             FanPwm::period,
             FanPwm::division.psc,
             Kvasir::Rcc::initResult());
    constexpr std::array<std::uint32_t, 4> duties{0, 300, 600, 1000};
    std::size_t                            step = 0;
    FanPwm::setPermille(duties[step]);
    Kvasir::Every<Clock> second{std::chrono::seconds{1}};
    unsigned             seconds   = 0;
    std::uint32_t        lastEdges = 0;
    while(true) {
        if(second.due()) {
            std::uint32_t const e      = edges.load();
            std::uint32_t const period = lastPeriod.load();
            // An Intel 4-pin fan gives 2 tach pulses per revolution: rpm = 60e6 / (2 * period).
            std::uint32_t const rpm = (e == lastEdges || period == 0) ? 0 : 30'000'000U / period;
            UC_LOG_I("duty {} permille: {} edges/s, {} rpm", duties[step], e - lastEdges, rpm);
            lastEdges = e;
            if(++seconds % 5 == 0) {
                step = (step + 1) % duties.size();
                FanPwm::setPermille(duties[step]);
            }
            apply(toggle(HW::Board::LedGreen{}));
        }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
