// 08_watchdog: Kvasir::Chip::reboot(), then Kvasir::Watchdog (the IWDG). A boot that is not the reboot's reboots through
// Chip::reboot() (announced to the printer, then SYSRESETREQ): the next boot must say "reset cause: software". That
// boot runs the watchdog - 500 ms, fed every 100 ms for 5 s, then no more: the next boot must say "reset cause: iwdg",
// and reboots again. A halt in the debugger does not trigger it (DBG_IWDG_STOP).
#include "HWConfig.hpp"
//
#include <array>
#include <chrono>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

struct WatchdogConfig {
    static constexpr auto overrunTime = std::chrono::milliseconds{500};
};

using Watchdog = Kvasir::Watchdog<WatchdogConfig>;

// fed while an announced reset waits for the log printer (kvasir/Runtime/AnnouncedReset.hpp)
template<>
struct Kvasir::AnnouncedReset::WatchdogFor<Kvasir::Tag::User> {
    using type = ::Watchdog;
};

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::ClockRecovery,
                                         HW::LedPinConfig>;

int main() {
    auto const cause = Kvasir::PM::resetCause();
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    if(cause != Kvasir::PM::ResetCause::software) {
        UC_LOG_I(
          "08_watchdog: rebooting through Kvasir::Chip::reboot() - expect reset cause software");
        auto const until = Clock::now() + std::chrono::milliseconds{50};   // the line leaves first
        while(Clock::now() < until) {}
        Kvasir::Chip::reboot();
    }
    UC_LOG_I("08_watchdog: PR {} RLR {}, fires after {} to {} us",
             Watchdog::setting.pr,
             Watchdog::setting.rlr,
             Watchdog::shortestUs,
             Watchdog::longestUs);
    Watchdog::arm();
    Kvasir::Every<Clock> feed{std::chrono::milliseconds{100}};
    auto const           stopAt = Clock::now() + std::chrono::seconds{5};
    bool                 told   = false;
    while(true) {
        if(feed.due()) {
            if(Clock::now() < stopAt) {
                Watchdog::feed();
            } else if(!told) {
                UC_LOG_W("not feeding any more - expect a reset");
                told = true;
            }
        }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
