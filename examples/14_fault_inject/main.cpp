// 14_fault_inject: faults on purpose with Kvasir::Fault::Inject (kvasir/Runtime/FaultInject.hpp) at the chip's
// Port::UnmappedAddress (0xF0000000, chip_stm32f413 chip/StartUp.hpp), the fault record they leave, and the default
// fatal end that brings the board back by itself. A tour across two resets: boot 1 sets off a load, boot 2 checks its
// record and sets off a store, boot 3 checks that one and runs on healthy. Judges itself: FAULTINJ|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::Fault::Inject::busFaultLoad(): one word load from Port::UnmappedAddress. 0xE0100000-0xFFFFFFFF is
//     Device memory, XN (PM0214 2.2.3 Table 13, md l.1219), reserved on this chip (RM0430 Rev 8 2.2.2 Table 1); a
//     load waits for its data, so the error is precise: CFSR.PRECISERR + BFARVALID, BFAR = the address (PM0214
//     4.4.12, md l.11280 / l.11246)
//   - Kvasir::Fault::Inject::busFaultStore(): one word store there. "The memory system can buffer a write to Device
//     memory" (PM0214 2.2.1, md l.1179) and the write buffer is on for the default memory map (ACTLR.DISDEFWBUF 0,
//     4.4.1, md l.10451-10459), so the error comes after the store retired: CFSR.IMPRECISERR, no fault address (4.4.12,
//     md l.11274). A dsb after the store waits for it
//   - the default fault handler, Fault::HandlerFor<>, and its default end OnFault::Panic: the CRC-checked fault record
//     (Fault::lastFault, the full form), a panic record of cause "fault" next to it, then the chip's reboot
//     (Port::Reboot: AnnouncedReset::announce() + SYSRESETREQ) - the next boot says "reset cause: software"
//   - Kvasir::Boot::ReportInMain + Boot::takePrevious(): the records taken once, printed by Boot::logBoot(cause,
//     previous) ("the run before this one ended in a fault ..."), and checked against the step that set them off
#include "HWConfig.hpp"
//
#include <array>
#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/BootLog.hpp>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/FaultInject.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <string_view>

using namespace std::chrono_literals;

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler
  = Kvasir::Fault::HandlerFor<>;   // its end: OnFault::Panic, the panic's: the chip's reboot

using Startup
  = Kvasir::Startup::Startup<HW::ClockSettings,
                             Clock,
                             FaultHandler,
                             HW::ComBackend,
                             Kvasir::Boot::ReportInMain,   // main takes the records and prints them
                             StackProtector,
                             HW::ClockRecovery,
                             HW::LedPinConfig>;

namespace {
constexpr std::uint32_t unmapped = Kvasir::Fault::Inject::unmappedAddress<>;
static_assert(unmapped == 0xF000'0000U,
              "chip_stm32f413's Port::UnmappedAddress");

// CFSR's BusFault bits (PM0214 4.4.12 BFSR, md l.11244: CFSR bits 15:8; Armv7-M ARM DDI0403E B3.2.15)
constexpr std::uint32_t preciseErr   = 1U << 9;
constexpr std::uint32_t impreciseErr = 1U << 10;
constexpr std::uint32_t bfarValid    = 1U << 15;

enum class Trigger : std::uint8_t { load, store };

struct Step {
    Trigger          trigger;
    std::string_view what;
};

constexpr std::array steps{
  Step{ Trigger::load, "busFaultLoad: a load from 0xF0000000"},
  Step{Trigger::store, "busFaultStore: a store to 0xF0000000"},
};

struct Tour {
    static constexpr std::uint32_t magicValue  = 0xFA17'1E14U;
    static constexpr std::uint32_t expectValue = 0xE7EC'7E14U;   // a fault of ours is under way
    std::uint32_t                  magic;
    std::uint32_t                  expect;
    std::uint32_t                  printerWasListening;
    std::uint32_t                  next;
    std::uint32_t                  ok;
    std::uint32_t                  fail;
};

// survives the reboot: started afresh on any boot that is not the tour's own reboot
[[gnu::section(".noInit")]] Tour volatile tour;

bool expect(bool             good,
            std::string_view what) {
    if(!good) { UC_LOG_E("FAULTINJ|FAIL|{}", what); }
    return good;
}

// The records against the step that set them off.
bool check(Step const&                   s,
           Kvasir::Boot::Previous const& previous) {
    if(!previous.fault) {
        UC_LOG_E("FAULTINJ|CHECK|{}|no fault record|FAIL", s.what);
        return false;
    }
    auto const& f = *previous.fault;
    using F       = Kvasir::Fault::FullRecord;
    bool good     = true;
    good          = expect(f.count == 1, "one fault") && good;
    good = expect((f.flags & F::faultRegs) != 0, "fault status registers recorded") && good;
    good = expect((f.flags & F::frameValid) != 0, "the stacked frame read") && good;
    if(s.trigger == Trigger::load) {
        good = expect((f.cfsr & (preciseErr | bfarValid)) == (preciseErr | bfarValid),
                      "PRECISERR + BFARVALID")
            && good;
        good = expect(f.bfar == unmapped, "BFAR = the unmapped address") && good;
    } else {
        good = expect((f.cfsr & impreciseErr) != 0, "IMPRECISERR") && good;
    }
    // OnFault::Panic: a panic of cause "fault" next to the fault record
    good = expect(previous.panic
                    && previous.panic->cause
                         == static_cast<std::uint32_t>(Kvasir::Panic::Cause::fault),
                  "a panic record of cause fault (OnFault::Panic)")
        && good;
    UC_LOG_I("FAULTINJ|CHECK|{}|{}|cfsr={:#010x}|hfsr={:#010x}|bfar={:#010x}|pc={:#010x}",
             s.what,
             std::string_view{good ? "ok" : "FAIL"},
             f.cfsr,
             f.hfsr,
             f.bfar,
             f.pc);
    return good;
}

[[noreturn]] void setOff(Trigger t) {
    if(t == Trigger::load) {
        Kvasir::Fault::Inject::busFaultLoad();
    } else {
        Kvasir::Fault::Inject::busFaultStore();
        Kvasir::Core::dsb();   // the buffered store completes - and its bus error arrives - here
    }
    // not reached when the access faults
    auto const until = Clock::now() + 10ms;
    while(Clock::now() < until) {}
    tour.expect = 0;
    tour.fail   = tour.fail + 1;
    UC_LOG_E("FAULTINJ|CHECK|{}|did not fault|FAIL",
             t == Trigger::load ? steps[0].what : steps[1].what);
    UC_LOG_I("FAULTINJ|DONE|ok={}|fail={}", tour.ok, tour.fail);
    Kvasir::Every<Clock> blink{500ms};
    while(true) {   // runs on: the tour failed, the board did not
        if(blink.due()) { apply(toggle(HW::Board::LedRed{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}
}   // namespace

int main() {
    auto const cause    = Kvasir::PM::resetCause();
    auto const previous = Kvasir::Boot::takePrevious();
    // the boot report (Boot::ReportInMain): the version and reset cause, then the records taken above
    Kvasir::Boot::logBoot(cause, previous);

    bool const tourBoot = cause == Kvasir::PM::ResetCause::software
                       && tour.magic == Tour::magicValue && tour.next != 0
                       && tour.next <= steps.size() && tour.expect == Tour::expectValue;
    tour.expect         = 0;
    // a printer that heard the panic's announced reset reconnects after it: the next lines must reach it
    if(tourBoot && tour.printerWasListening == 1U) {
        (void)Kvasir::AnnouncedReset::waitForPrinter(3s);
    }
    if(!tourBoot) {
        UC_LOG_I(
          "14_fault_inject: reset cause {}: the tour starts ({} steps, unmapped address {:#010x})",
          cause,
          steps.size(),
          unmapped);
        tour.magic               = Tour::magicValue;
        tour.next                = 0;
        tour.ok                  = 0;
        tour.fail                = 0;
        tour.printerWasListening = 0;
        (void)Kvasir::AnnouncedReset::waitForPrinter(3s);
    } else {
        if(check(steps[tour.next - 1], previous)) {
            tour.ok = tour.ok + 1;
        } else {
            tour.fail = tour.fail + 1;
        }
    }

    if(tour.next < steps.size()) {
        auto const k = tour.next;
        tour.next    = k + 1;
        UC_LOG_I("FAULTINJ|STEP|{}|{}", k, steps[k].what);
        auto const until = Clock::now() + 50ms;   // the line leaves before the fault
        while(Clock::now() < until) {}
        tour.expect              = Tour::expectValue;
        tour.printerWasListening = Kvasir::AnnouncedReset::printerListening() ? 1U : 0U;
        setOff(steps[k].trigger);
    }

    tour.next = 0;   // done: a later reboot starts a new tour
    UC_LOG_I("FAULTINJ|DONE|ok={}|fail={}", tour.ok, tour.fail);
    Kvasir::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Board::LedGreen{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
