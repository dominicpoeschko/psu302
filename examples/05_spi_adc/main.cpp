// 05_spi_adc: Kvasir::Spi::Master read-only - the two LTC2401 ADCs (V on SPI1, I on SPI5). CS low,
// SDO low = a conversion is ready (EOC, LTC2401 data sheet "Serial Interface"), then 4 bytes, decoded
// by kvasir_devices' SPI/chips/Ltc2400.hpp. F0 is held high: the internal oscillator, 50 Hz rejection.
#include "HWConfig.hpp"
//
#include <kvasir/Devices/SPI/chips/Ltc2400.hpp>
//
#include <array>
#include <chip/Spi.hpp>
#include <chrono>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <string_view>

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

// SPI mode 0 like the old firmware; the LTC2401 reads at up to 2 MHz in external SCK mode - the
// driver takes the next lower setting.
using VAdc = Kvasir::Spi::Master<HW::ClockTree,
                                 1,
                                 Kvasir::Spi::Config{.maxHz = 2'000'000},
                                 HW::Board::VAdcSck,
                                 HW::Board::VAdcSdo,
                                 Kvasir::Io::NotUsed<>,
                                 HW::Board::vAdcAf>;
using IAdc = Kvasir::Spi::Master<HW::ClockTree,
                                 5,
                                 Kvasir::Spi::Config{.maxHz = 2'000'000},
                                 HW::Board::IAdcSck,
                                 HW::Board::IAdcSdo,
                                 Kvasir::Io::NotUsed<>,
                                 HW::Board::iAdcAf>;

struct AdcPins {
    static constexpr auto initStepPinConfig = list(makeOutputInitHigh(HW::Board::VAdcCs{}),
                                                   makeOutputInitHigh(HW::Board::VAdcF0{}),
                                                   makeOutputInitHigh(HW::Board::IAdcCs{}),
                                                   makeOutputInitHigh(HW::Board::IAdcF0{}));
};

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::ClockRecovery,
                                         HW::LedPinConfig,
                                         VAdc,
                                         IAdc,
                                         AdcPins>;

namespace {
namespace Ltc = Kvasir::SPI::Ltc2400;

enum class Read : std::uint8_t { notReady, ok, noPart };

// The LTC2401's own protocol (data sheet "Serial Interface Operation Modes", external SCK): CS low,
// after t1 (150 ns) SDO tells whether a conversion is waiting; low = 32 bits to clock out, and the
// 32nd falling SCK edge starts the next conversion, so SDO is high again afterwards - a MISO that
// stays low is no part at all (all zeros decode as a valid 0-).
template<typename Bus,
         typename Cs,
         typename Sdo>
Read readIfReady(std::uint32_t& word) {
    apply(clear(Cs{}));
    bool busy = false;
    for(int i = 0; i < 8; ++i) { busy = apply(read(Sdo{})); }   // >= 150 ns at 100 MHz
    if(busy) {
        apply(set(Cs{}));
        return Read::notReady;
    }
    word = 0;
    for(int i = 0; i < 4; ++i) { word = (word << 8) | Bus::transfer(0xFF); }
    // transfer() returns on RXNE, before the 32nd falling SCK edge; SDO is valid tKQ <= 200 ns
    // after that edge (data sheet timing table). Read it too early and a good frame looks like
    // "no part" (2026-10-06, about every other frame).
    Bus::waitIdle();
    bool sdoHigh = false;
    for(int i = 0; i < 16; ++i) { sdoHigh = apply(read(Sdo{})); }   // >= 200 ns at 100 MHz
    apply(set(Cs{}));
    return sdoHigh ? Read::ok : Read::noPart;
}

template<typename Bus,
         typename Cs,
         typename Sdo>
void readAdc(std::string_view which) {
    std::uint32_t word{};
    switch(readIfReady<Bus, Cs, Sdo>(word)) {
    case Read::notReady: return;
    case Read::noPart: UC_LOG_W("{}: SDO stayed low after the frame - no LTC2401?", which); return;
    case Read::ok:     break;
    }
    auto const d = Ltc::decode(word);
    if(d.kind != Ltc::Decoded::Kind::ok) {
        UC_LOG_W("{}: word {:#010x} is not a frame ({})", which, word, d.kind);
        return;
    }
    UC_LOG_I("{}: word {:#010x} -> {} counts of 2^28, {}, clamped {}",
             which,
             word,
             d.sample.counts,
             d.sample.range,
             d.sample.clamped);
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    UC_LOG_I("05_spi_adc: SCK {} Hz (SPI1) / {} Hz (SPI5)", VAdc::sckHz, IAdc::sckHz);
    Kvasir::Every<Clock> poll{std::chrono::milliseconds{10}};
    while(true) {
        if(poll.due()) {
            readAdc<VAdc, HW::Board::VAdcCs, HW::Board::VAdcSdo>("V");
            readAdc<IAdc, HW::Board::IAdcCs, HW::Board::IAdcSdo>("I");
        }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
