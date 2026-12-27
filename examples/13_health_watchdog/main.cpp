// 13_health_watchdog: the gated IWDG, Kvasir::Watchdog<Config> with gatedFeed (chip/Watchdog.hpp), fed only by the
// health supervisor (kvasir/Health/Health.hpp). Two checks - "blink" from a main-loop turn(), "tick" from TIM13's update
// interrupt at 100 Hz - and Kvasir::Health::Supervisor, which feeds the watchdog only while both check in. A tour
// across boots like test_examples 98_health_watchdog's: each boot silences one check and the next boot names it
// from the starvation record; the last step hangs the main loop, which the watchdog catches with no record. Judges
// itself: HEALTH|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::Watchdog<Config> with gatedFeed = true: the plain arm() and feed() do not compile; arm(FeedKey) and
//     feed(FeedKey) take the supervisor's key, its first service() arms. Its Timeout (Health::WatchdogShape) is the
//     shortest timeout, with the LSI at its fastest. No holdOff(): the IWDG cannot be stopped (RM0430 Rev 8 22.3,
//     md l.29060); after a reset it runs again only once software starts it (22.3.1, l.29066: unless the hardware
//     watchdog option, WDG_SW = 0 - this board's option bytes have the software watchdog, psu302/CLAUDE.md)
//   - Kvasir::Health::Check<C> in an entry's Extends, Health::checkIn<C>() where the progress is (one store; from an
//     interrupt too)
//   - the default StopFeeding policy: the starved check named in the log and in a CRC-checked .noInit record, the
//     coming reset announced to the printer, then the IWDG bites (reset cause iwdg); Supervisor::takeLastStarvation()
//     at the next boot
//   - the statistics: each check's longest silence (Supervisor::worstMs)
#include "HWConfig.hpp"
//
#include <chip/Timer.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/Health/Health.hpp>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <string_view>

using namespace std::chrono_literals;

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

namespace {
enum class Silence : std::uint32_t { none, blink, tick };

// what this boot silences, decided in main
std::uint32_t volatile silence = 0;
}   // namespace

struct BlinkHealth {
    static constexpr std::string_view name        = "blink";
    static constexpr auto             maxInterval = 300ms;
};

struct TickHealth {
    static constexpr std::string_view name        = "tick";
    static constexpr auto             maxInterval = 50ms;
};

namespace Ticks { void onTick(); }   // namespace Ticks

// TIM13's update interrupt at 100 Hz: the "tick" check comes from an interrupt
using CheckTick = Kvasir::Timer::Tick<HW::ClockTree, 13, 100, &Ticks::onTick>;

// the blink: a main-loop turn, checking in each time it toggles
struct Blink {
    // a static: its first deadline is a constant, not a SysTick read before the clock runs
    static inline Kvasir::Every<Clock> every{100ms, Clock::time_point{}};

    static void turn() {
        if(every.due()) {
            apply(toggle(HW::Board::LedGreen{}));
            if(silence != static_cast<std::uint32_t>(Silence::blink)) {
                Kvasir::Health::checkIn<BlinkHealth>();
            }
        }
    }

    using Extends = brigand::list<Kvasir::Startup::Extend<Kvasir::Hook::MainLoop, &turn>,
                                  Kvasir::Health::Check<BlinkHealth>,
                                  Kvasir::Health::Check<TickHealth>>;
};

namespace Ticks {
void onTick() {
    if(silence != static_cast<std::uint32_t>(Silence::tick)) {
        Kvasir::Health::checkIn<TickHealth>();
    }
}
}   // namespace Ticks

// gated: only the supervisor arms and feeds it
struct WatchdogConfig {
    static constexpr auto overrunTime = std::chrono::milliseconds{500};
    static constexpr bool gatedFeed   = true;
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
                                         HW::LedPinConfig,
                                         CheckTick,
                                         Blink>;

struct HealthConfig {
    static constexpr auto period = 10ms;
};

using Health = Kvasir::Health::Supervisor<Startup, Watchdog, Clock, HealthConfig>;

namespace {
enum class Step : std::uint32_t { start, blink, tick, hang, done };

struct Tour {
    static constexpr std::uint32_t magicValue  = 0xEA17'7E13U;
    static constexpr std::uint32_t expectValue = 0xE7EC'7E13U;
    std::uint32_t                  magic;
    std::uint32_t                  expect;
    std::uint32_t                  step;   // what the previous boot did
    std::uint32_t                  ok;
    std::uint32_t                  fail;
};

// survives every reset: started afresh on any boot that is not the tour's own watchdog reset
[[gnu::section(".noInit")]] Tour volatile tour;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        tour.ok = tour.ok + 1;
    } else {
        tour.fail = tour.fail + 1;
    }
    UC_LOG_I("HEALTH|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

// run supervised for `d`, everything checking in except what `silence` says
void runFor(std::chrono::milliseconds d) {
    auto const until = Clock::now() + d;
    while(Clock::now() < until) {
        Startup::run<Kvasir::Hook::MainLoop>();
        Health::service();
    }
}

// the IWDG's reset comes Watchdog::shortestUs .. longestUs after the last feed (the LSI is 16.1 .. 47 kHz,
// chip/Watchdog.hpp)
constexpr auto watchdogLongest = std::chrono::milliseconds{Watchdog::longestUs / 1000};
}   // namespace

int main() {
    // No Health::holdOff(): the IWDG has no disarm, and after a reset it is stopped until the supervisor's first
    // service() starts it (see the header).
    auto const cause = Kvasir::PM::resetCause();
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    auto const last = Health::takeLastStarvation();
    if(last) {
        UC_LOG_I("HEALTH|RECORD|check #{} '{}'|silent {} ms|allowed {} ms",
                 last->check,
                 last->check < 2 ? Health::name(last->check) : std::string_view{"?"},
                 last->silentMs,
                 last->allowedMs);
    }
    bool const tourBoot = cause == Kvasir::PM::ResetCause::iwdg && tour.magic == Tour::magicValue
                       && tour.expect == Tour::expectValue;
    tour.expect         = 0;
    // a printer that heard the last announced reset reconnects after it: wait until it listens again (nothing arms
    // the watchdog before the supervisor's first turn)
    if(tourBoot) { (void)Kvasir::AnnouncedReset::waitForPrinter(3s); }

    auto const previous = tourBoot ? static_cast<Step>(tour.step) : Step::start;
    switch(previous) {
    case Step::start:
        UC_LOG_I(
          "13_health_watchdog: IWDG PR {} RLR {}, fires {} to {} us after the last feed; the tour "
          "starts",
          Watchdog::setting.pr,
          Watchdog::setting.rlr,
          Watchdog::shortestUs,
          Watchdog::longestUs);
        (void)Kvasir::AnnouncedReset::waitForPrinter(3s);
        tour.magic = Tour::magicValue;
        tour.ok    = 0;
        tour.fail  = 0;
        break;
    case Step::blink:
        judge(last && last->check < 2 && Health::name(last->check) == "blink"
                && last->silentMs > 300 && last->silentMs <= 300 + 2 * HealthConfig::period.count(),
              "silenced blink: named, silent just over 300 ms");
        break;
    case Step::tick:
        judge(last && last->check < 2 && Health::name(last->check) == "tick" && last->silentMs > 50
                && last->silentMs <= 50 + 2 * HealthConfig::period.count(),
              "silenced tick (an interrupt's check): named, silent just over 50 ms");
        break;
    case Step::hang:
        judge(!last, "main loop hung: the watchdog bit, no starvation record (nobody judged)");
        break;
    case Step::done: break;
    }

    // a second of healthy, supervised running first; the supervisor's first turn arms the watchdog
    runFor(1s);
    judge(Health::worstMs(0) < 300 && Health::worstMs(1) < 50,
          "healthy second: both checks within their windows");

    Step const next = previous == Step::start ? Step::blink
                    : previous == Step::blink ? Step::tick
                    : previous == Step::tick  ? Step::hang
                                              : Step::done;
    if(next == Step::done) {
        UC_LOG_I("HEALTH|DONE|ok={}|fail={}", tour.ok, tour.fail);
        while(true) {   // healthy from here on: supervised, the watchdog fed
            Startup::run<Kvasir::Hook::MainLoop>();
            Health::service();
        }
    }
    UC_LOG_I("HEALTH|STEP|{}",
             std::string_view{next == Step::blink  ? "silencing blink"
                              : next == Step::tick ? "silencing tick"
                                                   : "hanging the main loop"});
    tour.step   = static_cast<std::uint32_t>(next);
    tour.expect = Tour::expectValue;
    if(next == Step::hang) {
        // a reset nobody announces otherwise: the printer stays off the chip through it
        (void)Kvasir::AnnouncedReset::announce(watchdogLongest + 1s);
        while(true) {}   // no supervisor turn: the IWDG runs out
    }
    silence = static_cast<std::uint32_t>(next == Step::blink ? Silence::blink : Silence::tick);
    // the supervisor starves the check, logs it, records it, announces the reset and stops feeding
    runFor(watchdogLongest + 2s);
    judge(false, "the watchdog did not bite");
    UC_LOG_I("HEALTH|DONE|ok={}|fail={}", tour.ok, tour.fail);
    silence = static_cast<std::uint32_t>(Silence::none);
    while(true) {   // the tour failed; the board runs on, supervised
        Startup::run<Kvasir::Hook::MainLoop>();
        Health::service();
    }
}

template struct Kvasir::Startup::Start<Startup>;
