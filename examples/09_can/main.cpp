// 09_can: Kvasir::Can::Bus - CAN1 on PB8/PB9 through the isolated ISO1050 (X5), 500 kbit/s. A frame
// 0x302 with a counter goes out every 500 ms; every frame received is logged and echoed back with
// id + 1. Once a second: what went out, what came in, and the error counters. An initialization that
// failed at boot (no INAK) is retried by the bus's Hook::MainLoop entry (Can::Bus::turn(), run by
// Startup::run<Kvasir::Hook::MainLoop>() below) on a doubling pause until it works.
#include "HWConfig.hpp"
//
#include "chip/Can.hpp"
//
#include <bit>
#include <chrono>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <string_view>

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

using Can = Kvasir::Can::
  Bus<HW::ClockTree, 1, 500'000, HW::Board::CanRx, HW::Board::CanTx, HW::Board::canAf, Clock>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::ClockRecovery,
                                         HW::LedPinConfig,
                                         Can>;

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    UC_LOG_I("09_can: 500 kbit/s, BRP {} TS1 {} TS2 {} = sample point {} permille, init {}",
             Can::timing.brp,
             Can::timing.ts1,
             Can::timing.ts2,
             Can::timing.samplePermille,
             Can::initFailed ? std::string_view{"FAILED (no INAK)"} : std::string_view{"ok"});

    Kvasir::Every<Clock> sendTick{std::chrono::milliseconds{500}};
    Kvasir::Every<Clock> reportTick{std::chrono::seconds{1}};
    std::uint32_t        counter = 0;
    std::uint32_t        sent    = 0;
    std::uint32_t        full    = 0;
    std::uint32_t        rx      = 0;
    bool                 failed  = Can::initFailed;
    while(true) {
        if(failed != Can::initFailed) {
            failed = Can::initFailed;
            UC_LOG_I("init {} (re-initialized {} times)",
                     failed ? std::string_view{"FAILED (no INAK)"} : std::string_view{"ok"},
                     Can::reinits);
        }
        if(sendTick.due()) {
            Kvasir::Can::Frame f{.id = 0x302, .dlc = 8};
            auto const         c = std::bit_cast<std::array<std::byte, 4>>(counter++);
            std::ranges::copy(c, f.data.begin());
            f.data[4] = std::byte{'p'};
            f.data[5] = std::byte{'s'};
            f.data[6] = std::byte{'u'};
            f.data[7] = std::byte{'3'};
            if(Can::send(f) == Kvasir::Can::Result::ok) {
                ++sent;
            } else {
                ++full;   // no mailbox free: nobody acknowledges, or no bus
            }
        }
        while(auto f = Can::receive()) {
            ++rx;
            UC_LOG_I(
              "rx id {:#x}{} dlc {}: {:02x} {:02x} {:02x} {:02x} {:02x} {:02x} {:02x} {:02x}",
              f->id,
              f->extended ? std::string_view{" ext"} : std::string_view{},
              f->dlc,
              std::to_integer<unsigned>(f->data[0]),
              std::to_integer<unsigned>(f->data[1]),
              std::to_integer<unsigned>(f->data[2]),
              std::to_integer<unsigned>(f->data[3]),
              std::to_integer<unsigned>(f->data[4]),
              std::to_integer<unsigned>(f->data[5]),
              std::to_integer<unsigned>(f->data[6]),
              std::to_integer<unsigned>(f->data[7]));
            auto echo = *f;
            echo.id   = f->id + 1;
            static_cast<void>(Can::send(echo));
        }
        if(reportTick.due()) {
            auto const s = Can::status();
            UC_LOG_I(
              "sent {} full {} rx {} overruns {} | tec {} rec {} lec {} bus-off {} passive {} init "
              "{}",
              sent,
              full,
              rx,
              Can::rxOverruns,
              s.tec,
              s.rec,
              s.lec,
              s.busOff,
              s.passive,
              s.initMode);
            apply(toggle(HW::Board::LedGreen{}));
        }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
