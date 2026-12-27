// 10_boot_guard: Kvasir::BootGuard on the STM32F413 - Kvasir::PM::resetKind() and the latched resetCause(). The
// guard reads the reset kind in its Startup entry, before main; main's boot report reads the cause again and must
// still see it (before the latch the first read cleared RCC_CSR's flags, the second said "unknown"). A tour across
// one reset: a fresh start, then an IWDG hang that the guard must count. Judges itself: RESETKIND|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::BootGuard::Guard<Config, Clock> in the Startup list right after the log backend, OnLimit::Log
//   - Kvasir::PM::resetKind() = toResetKind(resetCause()) (chip/ResetCause.hpp): iwdg -> watchdogTimeout
//   - resetCause() latched once per run: the same cause on every call, RCC_CSR's flags cleared after the first
#include "HWConfig.hpp"
//
#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/BootGuard.hpp>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <string_view>

using namespace std::chrono_literals;

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

struct WatchdogConfig {
    static constexpr auto overrunTime = 500ms;
};

using Watchdog = Kvasir::Watchdog<WatchdogConfig>;

// fed while an announced reset waits for the log printer (kvasir/Runtime/AnnouncedReset.hpp)
template<>
struct Kvasir::AnnouncedReset::WatchdogFor<Kvasir::Tag::User> {
    using type = ::Watchdog;
};

struct GuardConfig {
    static constexpr std::uint16_t limit = 2;
};

using Guard = Kvasir::BootGuard::Guard<GuardConfig, Clock>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Guard,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::ClockRecovery,
                                         HW::LedPinConfig>;

namespace {
namespace BG = Kvasir::BootGuard;
namespace PM = Kvasir::PM;

enum class Phase : std::uint32_t { start, hang, done };

struct Tour {
    static constexpr std::uint32_t magicValue = 0xB007'6A2DU;
    std::uint32_t                  magic;
    std::uint32_t                  phase;
    std::uint32_t                  ok;
    std::uint32_t                  fail;
};

// survives every reset: reset on a fresh start (a cause other than iwdg, or no magic)
[[gnu::section(".noInit")]] Tour volatile tour;

// RCC_CSR's reset flags right now: all clear once resetCause() has run (RM0430 Rev 8 6.3.24, RMVF)
bool flagsCleared() {
    using CSR    = Kvasir::Peripheral::RCC::Registers<>::CSR;
    auto const r = apply(read(CSR::lpwrrstf),
                         read(CSR::wwdgrstf),
                         read(CSR::wdgrstf),
                         read(CSR::sftrstf),
                         read(CSR::porrstf),
                         read(CSR::borrstf),
                         read(CSR::padrstf));
    return r[CSR::lpwrrstf] == 0 && r[CSR::wwdgrstf] == 0 && r[CSR::wdgrstf] == 0
        && r[CSR::sftrstf] == 0 && r[CSR::porrstf] == 0 && r[CSR::borrstf] == 0
        && r[CSR::padrstf] == 0;
}

void judge(bool             good,
           std::string_view what) {
    if(good) {
        tour.ok = tour.ok + 1;
    } else {
        tour.fail = tour.fail + 1;
    }
    auto const& r = Guard::report();
    UC_LOG_I("RESETKIND|CHECK|{}|cause={}|kind={}|verdict={}|last={}|consecutive={}|{}",
             what,
             PM::resetCause(),
             PM::resetKind(),
             BG::name(r.verdict),
             BG::name(static_cast<BG::Failure>(r.state.lastFailure)),
             r.state.consecutive,
             std::string_view{good ? "ok" : "FAIL"});
}

// what holds on every boot: the cause is latched (the guard read it first), the kind is its mapping, the flags
// are gone
void judgeLatch(PM::ResetCause cause) {
    judge(PM::resetCause() == cause && PM::resetKind() == PM::toResetKind(cause) && flagsCleared(),
          "latched, flags cleared");
}
}   // namespace

int main() {
    auto const cause = PM::resetCause();
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    bool const  tourBoot = cause == PM::ResetCause::iwdg && tour.magic == Tour::magicValue
                        && tour.phase == static_cast<std::uint32_t>(Phase::hang);
    auto const& r        = Guard::report();

    if(!tourBoot) {
        UC_LOG_I("10_boot_guard: the tour starts (limit {})", GuardConfig::limit);
        tour.magic = Tour::magicValue;
        tour.ok    = 0;
        tour.fail  = 0;
        judgeLatch(cause);
        BG::state.store(BG::State{});   // a known start: no failures, no flags
        tour.phase = static_cast<std::uint32_t>(Phase::hang);
        UC_LOG_W("10_boot_guard: not feeding the {} ms watchdog - expect a reset", 500);
        Watchdog::arm();
    } else {
        // without the latch the guard's read would have cleared the flags and this boot would say "unknown"
        judgeLatch(cause);
        judge(PM::resetKind() == Kvasir::ResetKind::watchdogTimeout
                && r.verdict == BG::Verdict::failure
                && static_cast<BG::Failure>(r.state.lastFailure) == BG::Failure::watchdog
                && r.state.consecutive == 1 && r.state.total == 1 && !r.atLimit(),
              "watchdog hang counted");
        tour.phase = static_cast<std::uint32_t>(Phase::done);
        UC_LOG_I("RESETKIND|DONE|ok={}|fail={}", tour.ok, tour.fail);
    }

    Kvasir::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Board::LedGreen{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
