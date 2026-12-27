// 15_serial_number: Kvasir::serialNumber() and Kvasir::serialNumberString() on the STM32F413 (chip_stm32f413
// chip/SerialNumber.hpp), the names every chip has: the 96-bit unique device ID (RM0430 Rev 8 35.1, base 0x1FFF 7A10)
// as 12 bytes and as 24 upper-case hex digits. The three words read with the volatile Memory::load must equal the
// bytes, the text must be the bytes' hex (Util/HexString.hpp), and the ID neither all zeros nor all ones. Judges
// itself: SERIAL|DONE|ok=..|fail=..
#include "HWConfig.hpp"
//
#include <array>
#include <chip/SerialNumber.hpp>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <kvasir/Register/Memory.hpp>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::ClockRecovery>;

namespace {
unsigned ok   = 0;
unsigned fail = 0;

void judge(bool             pass,
           std::string_view what) {
    (pass ? ok : fail) += 1;
    UC_LOG_I("SERIAL|CHECK|{}|{}", what, std::string_view{pass ? "ok" : "FAIL"});
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    std::array<std::uint32_t, 3> words{};
    for(std::size_t i = 0; i != words.size(); ++i) {
        words[i] = Kvasir::Memory::load<std::uint32_t>(Kvasir::SerialNumber::addresses[i]);
    }
    UC_LOG_I("SERIAL|UID|{:#010x}|{:#010x}|{:#010x}", words[0], words[1], words[2]);

    auto const sn = Kvasir::serialNumber();
    judge(sn.size() == 12 && std::memcmp(sn.data(), words.data(), sn.size()) == 0,
          "serialNumber(): the three UID words from U_ID[31:0] up, in memory byte order");

    auto const text = Kvasir::serialNumberString();
    UC_LOG_I("SERIAL|TEXT|{}", std::string_view{text});
    judge(std::string_view{text} == std::string_view{Kvasir::hexString(sn)} && text.size() == 24,
          "serialNumberString(): the 12 bytes as 24 upper-case hex digits");

    bool allZero = true;
    bool allOnes = true;
    for(auto const w : words) {
        allZero = allZero && w == 0U;
        allOnes = allOnes && w == 0xFFFF'FFFFU;
    }
    judge(!allZero && !allOnes, "the UID is neither all zeros nor all ones");

    UC_LOG_I("SERIAL|DONE|ok={}|fail={}", ok, fail);
    while(true) { Startup::run<Kvasir::Hook::MainLoop>(); }
}

template struct Kvasir::Startup::Start<Startup>;
