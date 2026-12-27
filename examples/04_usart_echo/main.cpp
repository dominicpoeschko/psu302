// 04_usart_echo: Kvasir::Usart::Port - USART1 on the DEBUG header X3 (PB6 TX, PB7 RX, 115200 8N1,
// 3.3 V TTL). Every byte received is sent back; once a second the counters are logged.
#include "HWConfig.hpp"
//
#include <array>
#include <chip/Usart.hpp>
#include <chrono>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

using Debug = Kvasir::Usart::
  Port<HW::ClockTree, 1, 115'200, HW::Board::DebugTx, HW::Board::DebugRx, HW::Board::debugAf>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::ClockRecovery,
                                         HW::LedPinConfig,
                                         Debug>;

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    UC_LOG_I("04_usart_echo: USART1 BRR {} ({} Hz from {} Hz)", Debug::brr, 115'200, Debug::fckHz);
    constexpr std::array hello{std::byte{'p'},
                               std::byte{'s'},
                               std::byte{'u'},
                               std::byte{'3'},
                               std::byte{'0'},
                               std::byte{'2'},
                               std::byte{'\r'},
                               std::byte{'\n'}};
    Debug::send(hello);
    Kvasir::Every<Clock>     second{std::chrono::seconds{1}};
    std::uint32_t            echoed = 0;
    std::optional<std::byte> b;
    while(true) {
        while(Debug::receive(b) && b.has_value()) {
            std::array const one{*b};
            echoed += static_cast<std::uint32_t>(Debug::send(one));
        }
        if(second.due()) {
            UC_LOG_I("echoed {} bytes, {} overruns, {} dropped",
                     echoed,
                     Debug::overruns,
                     Debug::rxDropped);
            apply(toggle(HW::Board::LedGreen{}));
        }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
