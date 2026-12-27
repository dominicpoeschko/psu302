// 02_timer_tick: Kvasir::Timer::Tick - TIM13's update interrupt at 50 kHz (the rate the firmware's
// DAC dither runs at), counted and compared with the SysTick clock once a second.
#include "HWConfig.hpp"
//
#include <atomic>
#include <chip/Timer.hpp>
#include <chrono>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>

namespace {
std::atomic<std::uint32_t> ticks{0};

void onTick() { ticks.store(ticks.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed); }
}   // namespace

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;
using DitherTick     = Kvasir::Timer::Tick<HW::ClockTree, 13, 50'000, &onTick, 0>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::ClockRecovery,
                                         HW::LedPinConfig,
                                         DitherTick>;

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    UC_LOG_I("02_timer_tick: TIM13 PSC {} ARR {} from {} Hz, clock init {}",
             DitherTick::division.psc,
             DitherTick::division.arr,
             Kvasir::Timer::kernelHz<HW::ClockTree, 13>,
             Kvasir::Rcc::initResult());
    Kvasir::Every<Clock> second{std::chrono::seconds{1}};
    std::uint32_t        last = ticks.load();
    auto                 then = Clock::now();
    while(true) {
        if(second.due()) {
            auto const    now = Clock::now();
            std::uint32_t t   = ticks.load();
            auto const    us  = std::chrono::duration_cast<std::chrono::microseconds>(now - then);
            UC_LOG_I("{} ticks in {} us: {} Hz",
                     t - last,
                     us.count(),
                     static_cast<std::uint64_t>(t - last) * 1'000'000U
                       / static_cast<std::uint64_t>(us.count()));
            last = t;
            then = now;
            apply(toggle(HW::Board::LedGreen{}));
        }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
