// 11_resources: the chip_stm32f413 drivers as Startup resources - pins provided by their MODER write,
// an EXTI line per Exti::Line, timers keyed by (TIMx, PSC, ARR) and their channels, ADC1 owned by one
// Adc::Single, the bus clocks provided by the ClockSettings and claimed by every driver - and the
// instance table behind them (chip/Instances.hpp, ClockTree::pclkHz<Bus> / timerHz<Bus> / supply).
//
// Only what the firmware itself drives: the fan PWM (TIM3 CH2, PB5), its tach (EXTI4, PB4) timed with
// TIM2, the unregulated-input ADC (PA1), the DEBUG USART (PB6/PB7). A Tick on TIM3 at the fan's 25 kHz
// shares the timer with the PWM: same PSC and ARR, so the two merge. Once a second: the tick count,
// the tach edges, the input in ADC counts.
//
// The conflicts these checks refuse are must-fail cases of the chip's conformance tree
// (chip_stm32f413/tests/conformance/resources_must_fail.cpp); README.md "What does not compile".
#include "HWConfig.hpp"
//
#include "Hardware.hpp"
//
#include <atomic>
#include <chip/Exti.hpp>
#include <chrono>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>

namespace {
std::atomic<std::uint32_t> ticks{0};
std::atomic<std::uint32_t> edges{0};

void onTick() { ticks.store(ticks.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed); }

void onTach() { edges.store(edges.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed); }

using Tree = HW::ClockTree;
}   // namespace

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;
using FanTach        = Kvasir::Exti::Line<HW::Board::FanSense, Kvasir::Exti::Edge::rising, &onTach>;
// TIM3 at the PWM's rate: the same (TIM3, PSC, ARR) as HW::FanPwm, one timer resource
using FanTick = Kvasir::Timer::Tick<Tree, 3, 25'000, &onTick, 3>;

// The instance table for this board's supply (DS11581 Table 67, chip/Instances.hpp): the ADC buses
// receive on SPI1/SPI5 (42 MHz at 2.7 V), the DAC buses only send (SPI2/3: 25 MHz either way).
static_assert(Tree::supply == Kvasir::Rcc::Supply::from2V7);
static_assert(HW::VAdcBus::maxSckHz == 42'000'000 && HW::IAdcBus::maxSckHz == 42'000'000);
static_assert(HW::VDacBus::maxSckHz == 25'000'000 && HW::IDacBus::maxSckHz == 25'000'000);
static_assert(Kvasir::Chip::spiMaxSckHz(1,
                                        Tree::supply,
                                        false)
              == 50'000'000);
static_assert(HW::Debug::I::bus == Kvasir::Rcc::Bus::apb2
              && HW::FanPwm::I::bus == Kvasir::Rcc::Bus::apb1);

using Settings = HW::ClockSettings;

using Startup = Kvasir::Startup::Startup<Settings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::ClockRecovery,
                                         HW::LedPinConfig,
                                         HW::Micros,
                                         HW::FanPwm,
                                         FanTick,
                                         FanTach,
                                         HW::Vin,
                                         HW::Debug>;

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    UC_LOG_I("11_resources: supply {}, APB1 {} Hz (timers {} Hz), APB2 {} Hz (timers {} Hz)",
             Tree::supply,
             Tree::pclkHz<Kvasir::Rcc::Bus::apb1>,
             Tree::timerHz<Kvasir::Rcc::Bus::apb1>,
             Tree::pclkHz<Kvasir::Rcc::Bus::apb2>,
             Tree::timerHz<Kvasir::Rcc::Bus::apb2>);
    UC_LOG_I("USART1 at {} Hz, SPI1 at {} Hz (SCK {} Hz, at most {}), TIM3 at {} Hz: PSC {} ARR {}",
             HW::Debug::fckHz,
             HW::VAdcBus::pclkHz,
             HW::VAdcBus::sckHz,
             HW::VAdcBus::maxSckHz,
             Kvasir::Timer::kernelHz<Tree, 3>,
             HW::FanPwm::division.psc,
             HW::FanPwm::period - 1);
    HW::FanPwm::setPermille(300);
    Kvasir::Every<Clock> second{std::chrono::seconds{1}};
    std::uint32_t        lastTicks = 0;
    std::uint32_t        lastEdges = 0;
    unsigned             reports   = 0;
    while(true) {
        if(second.due()) {
            std::uint32_t const t = ticks.load();
            std::uint32_t const e = edges.load();
            auto const          v = HW::Vin::read();
            UC_LOG_I("ticks/s {} tach edges/s {} vin {} counts",
                     t - lastTicks,
                     e - lastEdges,
                     v ? *v : 0xFFFFU);
            lastTicks = t;
            lastEdges = e;
            if(++reports == 3) { UC_LOG_I("RESOURCES|DONE"); }
            apply(toggle(HW::Board::LedGreen{}));
        }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
