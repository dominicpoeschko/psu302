// 06_i2c_temp: Kvasir::I2c::Master - the heatsink TC74 on I2C3 (PA8/PC9, 50 kHz). Both addresses
// are tried (the schematic says TC74A1 = 0x49, the old firmware read 0x48; the board answers at
// 0x48), again once a second until one answers, then that one is read once a second: RTR
// (command 0x00), a signed byte in degrees C.
//
// Once the sensor answered, a standby tour through its CONFIG register with Master::writeRegister (START,
// address+W, command, data, STOP: the SMBus "write byte") and readRegister: SHDN set (standby), read back, SHDN
// clear (normal), read back, then DATA_RDY awaited before the next temperature read. Judges itself:
// TC74|DONE|ok=..|fail=..
#include "HWConfig.hpp"
//
#include <array>
#include <chip/I2c.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <optional>
#include <string_view>

using namespace std::chrono_literals;

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

using TempBus = Kvasir::I2c::
  Master<HW::ClockTree, 3, 50'000, HW::Board::TempScl, HW::Board::TempSda, HW::Board::tempAf>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::ClockRecovery,
                                         HW::LedPinConfig,
                                         TempBus>;

namespace {
using Kvasir::I2c::Result;

// The TC74's two commands (Microchip DS21462D Table 4-1, TC74.md l.309): RTR 0x00 reads TEMP, RWCR 0x01 reads and
// writes CONFIG - a write is the "Write Byte Format" (Figure 3-1, l.272: address+W, command, data).
constexpr std::byte rtr{0x00};
constexpr std::byte rwcr{0x01};

// CONFIG (Table 4-2, l.317-318): D7 SHDN, read/write, 1 = standby; D6 DATA_RDY, read only, 1 = ready; D5..D0
// reserved, read as 0. In standby the converter is halted and TEMP frozen, the serial port works (3.1.1, l.223-225).
constexpr std::uint8_t shdn    = 0x80;
constexpr std::uint8_t dataRdy = 0x40;

// DATA_RDY is reset at power-up and when SHDN is set (Table 4-2 Note 1, l.323) and comes back a conversion after
// SHDN clears (Figure 4-1, l.330). A conversion is at most 250 ms after a POR (1.0 Note 2, l.112), the rate a
// nominal 8 samples/s (l.52): twice that maximum bounds the wait, polled every 10 ms.
constexpr auto readyBound = 500ms;
constexpr auto readyPoll  = 10ms;

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
        UC_LOG_I("TC74|CHECK|{}|ok", what);
    } else {
        ++fail;
        UC_LOG_E("TC74|CHECK|{}|FAIL", what);
    }
}

std::optional<std::uint8_t> readConfig(std::uint8_t address) {
    std::array<std::byte, 1> c{};
    if(TempBus::readRegister(address, rwcr, c) != Result::ok) { return std::nullopt; }
    return static_cast<std::uint8_t>(c[0]);
}

bool writeConfig(std::uint8_t address,
                 std::uint8_t config) {
    std::array const bytes{std::byte{config}};
    auto const       r = TempBus::writeRegister(address, rwcr, bytes);
    UC_LOG_I("TC74 CONFIG <- {:#04x}: {}", config, r);
    return r == Result::ok;
}

// the main-loop entries keep running while a step waits
void pause(std::chrono::milliseconds d) {
    auto const until = Clock::now() + d;
    while(Clock::now() < until) { Startup::run<Kvasir::Hook::MainLoop>(); }
}

// Standby and back; true when the sensor is in normal mode afterwards (else the loop writes it again).
bool standbyTour(std::uint8_t address) {
    bool const          toStandby = writeConfig(address, shdn);
    auto const          standby   = readConfig(address);
    std::uint32_t const s         = standby.value_or(0xFFU);
    UC_LOG_I("TC74 CONFIG in standby: {:#04x}", s);
    judge(toStandby && standby && (*standby & shdn) != 0 && (*standby & dataRdy) == 0,
          "standby: SHDN reads 1, DATA_RDY reset by it");

    bool const          toNormal = writeConfig(address, 0x00);
    auto const          normal   = readConfig(address);
    std::uint32_t const n        = normal.value_or(0xFFU);
    UC_LOG_I("TC74 CONFIG back in normal mode: {:#04x}", n);
    judge(toNormal && normal && (*normal & shdn) == 0, "normal: SHDN reads 0");

    auto const                  from = Clock::now();
    std::optional<std::uint8_t> c    = normal;
    while((!c || (*c & dataRdy) == 0) && Clock::now() - from < readyBound) {
        pause(readyPoll);
        c = readConfig(address);
    }
    auto const took = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - from);
    judge(c && (*c & dataRdy) != 0, "DATA_RDY set after the first conversion, within 500 ms");
    UC_LOG_I("TC74 DATA_RDY after {}", took);
    UC_LOG_I("TC74|DONE|ok={}|fail={}", ok, fail);
    return toNormal && normal && (*normal & shdn) == 0;
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    UC_LOG_I("06_i2c_temp: I2C3 CCR {} TRISE {}", TempBus::ccr, TempBus::trise);
    std::uint8_t address = 0;
    bool         normalOwed
      = false;   // the tour's way back to normal mode failed: written again each second
    auto const probe = [&] {
        for(std::uint8_t a : {std::uint8_t{0x48}, std::uint8_t{0x49}}) {
            std::array<std::byte, 1> t{};
            auto const               r = TempBus::readRegister(a, rtr, t);
            UC_LOG_I("TC74 at {:#04x}: {}", a, r);
            if(r == Result::ok && address == 0) { address = a; }
        }
        if(address != 0) { normalOwed = !standbyTour(address); }
    };
    probe();
    Kvasir::Every<Clock> second{1s};
    while(true) {
        if(second.due()) {
            if(address == 0) {
                probe();   // no answer yet: try again, the sensor may come later
            } else {
                if(normalOwed) { normalOwed = !writeConfig(address, 0x00); }
                std::array<std::byte, 1> t{};
                auto const               r = TempBus::readRegister(address, rtr, t);
                UC_LOG_I("{}: {} degC, bus resets {}",
                         r,
                         static_cast<std::int8_t>(t[0]),
                         TempBus::resets);
                apply(toggle(HW::Board::LedGreen{}));
            }
        }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
