// 01_blink: the chip package on its own - linker script, vector table, the clock tree from the
// 8 MHz crystal to 100 MHz, SysTick, two pins, the RTT log, the reset cause - and the clock's
// recovery: at tick 4 the example puts the chip back into the state coreClockInit leaves when the
// crystal does not start (SYSCLK on the 16 MHz HSI, the PLL off, FLASH_ACR at reset), and
// HW::ClockRecovery (chip/ClockRecovery.hpp, a Hook::MainLoop entry) switches it to the PLL again.
// The chip contract's identity and probe queries in one line: Kvasir::Chip::part / partName (chip/Variant.hpp, from
// the package's KVASIR_CHIP_STM32F413RG define) and Kvasir::Chip::debuggerPresent() (chip/DebuggerPresent.hpp: always
// true on this chip - it keeps no "a probe was seen" bit).
#include "HWConfig.hpp"
//
#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <type_traits>

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::ClockRecovery,
                                         HW::LedPinConfig>;

namespace {
// What Rcc::ClockTree::init() leaves when HSERDY does not come: SYSCLK on the HSI, the PLL off, the prescalers and
// FLASH_ACR at their reset values, HSEON set (Rcc::initResult() hseDidNotStart). The order is RM0430 Rev 8 3.4.1's
// "Decreasing the CPU frequency" (md l.3101): the clock source first and read back, then the wait states. The HSE is
// running here, so the recovery finds HSERDY set and switches over on its first due turn.
void fallBackToHsi() {
    using RCC   = Kvasir::Peripheral::RCC::Registers<>;
    using FLASH = Kvasir::Peripheral::FLASH::Registers<>;
    using Kvasir::Register::value;
    apply(write(RCC::CFGR::sw, value<std::uint32_t, 0b00>()));   // HSI
    static_cast<void>(
      Kvasir::Register::waitUntil<Kvasir::Chip::SwsBound, Kvasir::Register::OnTimeout::Report>(
        Kvasir::Register::FieldValue<std::remove_cvref_t<decltype(RCC::CFGR::sws)>, 0b00U>{}));
    apply(clear(RCC::CR::pllon));
    apply(write(RCC::CFGR::hpre, value<std::uint32_t, 0>()),
          write(RCC::CFGR::ppre1, value<std::uint32_t, 0>()),
          write(RCC::CFGR::ppre2, value<std::uint32_t, 0>()));
    apply(FLASH::ACR::
            overrideDefaults());   // reset value 0 (3.8.1): latency 0, caches and prefetch off
}

constexpr unsigned fallBackAtTick = 4;
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    UC_LOG_I("01_blink on {}: clock init {}, SYSCLK {} Hz, PLL M {} N {} P {} Q {}",
             HW::Board::name,
             Kvasir::Rcc::initResult(),
             HW::ClockTree::sysclkHz,
             HW::ClockTree::pll.m,
             HW::ClockTree::pll.n,
             HW::ClockTree::pll.p,
             HW::ClockTree::pll.q);
    UC_LOG_I("01_blink: part {} ({}), debugger present {}",
             Kvasir::Chip::partName,
             Kvasir::Chip::part,
             Kvasir::Chip::debuggerPresent());
    Kvasir::Every<Clock> blink{std::chrono::milliseconds{500}};
    unsigned             ticks     = 0;
    std::uint32_t        recovered = HW::ClockRecovery::recoveries();
    while(true) {
        if(blink.due()) {
            apply(toggle(HW::Board::LedGreen{}));
            UC_LOG_I("tick {}", ticks++);
            if(ticks == fallBackAtTick) {
                fallBackToHsi();
                UC_LOG_W("clock: back on the 16 MHz HSI as after a crystal that did not start: {}",
                         Kvasir::Rcc::initResult());
            }
        }
        Startup::run<Kvasir::Hook::MainLoop>();   // StackProtector, HW::ClockRecovery
        if(HW::ClockRecovery::recoveries() != recovered) {
            recovered = HW::ClockRecovery::recoveries();
            UC_LOG_I("clock: recovered, init {}, SYSCLK {} Hz ({} recoveries)",
                     Kvasir::Rcc::initResult(),
                     HW::ClockTree::sysclkHz,
                     recovered);
        }
    }
}

template struct Kvasir::Startup::Start<Startup>;
