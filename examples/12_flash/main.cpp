// 12_flash: a power-cut-safe record in the STM32F413's own flash - Kvasir::Flash::CellStore on Kvasir::Nvm::Region.
// A boot counter in sectors 9-10 (2 x 128 KiB from 0x080A 0000, RM0430 Rev 8 Table 5); every boot stores the next
// count. Judges itself: FLASH|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::Nvm::Region<Base, Sectors> (chip/Flash.hpp): sectors of one size as a Kvasir::Hal::NorRegion, checked
//     at compile time (chip/FlashLayout.hpp), 16-byte pages (the 128-bit flash row, RM0430 3.5.4)
//   - Kvasir::Flash::CellStore<Region, T>: load, store (sequence, block, cell, whether it erased), a reload after
//     forget() that reads the flash again
//   - the image check: a Region over the image's own sectors (0-1) is refused, CellError::overlapsImage, nothing
//     erased - Kvasir::Hal::FlashRegionBase::outsideImage() against _LINKER_image_end_flash_
//   - the example's own linker script (flash.ld): the image ends before sector 9, so a J-Link download erases neither
//     the counter nor psu302's calibration in sector 11
#include "HWConfig.hpp"
//
#include <chip/Flash.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/Register/Memory.hpp>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/CellStore.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <optional>
#include <string_view>

using namespace std::chrono_literals;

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
// sectors 9 and 10; sector 11 (0x080E 0000) is psu302's calibration and stays out
constexpr std::uint32_t base = 0x080A'0000;
using Region                 = Kvasir::Nvm::Region<base, 2>;
static_assert(base + Region::sectorCount() * Region::sectorBytes <= 0x080E'0000,
              "the example's region must not reach psu302's calibration sector 11");
static_assert(Region::sectorBytes == 128 * 1024 && Region::pageBytes == 16);

using Counter = Kvasir::Flash::CellStore<Region, std::uint32_t>;
static_assert(Counter::cellBytes == 32,
              "16 bytes of header, the count, padded to two 16-byte pages");

// sectors 0-1: the image's own - every call is refused before the flash is touched
using OverImage = Kvasir::Flash::CellStore<Kvasir::Nvm::Region<0x0800'0000, 2>, std::uint32_t>;

std::uint32_t ok{};
std::uint32_t fail{};

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("FLASH|{}|{}", what, good ? std::string_view{"ok"} : std::string_view{"FAIL"});
}
}   // namespace

int main() {
    judge(Region::outsideImage(), "region outside the image");

    std::uint32_t count{};
    bool const    found = Counter::load(count);
    auto const    stats = Counter::stats();
    UC_LOG_I("12_flash: {} boot count {} (sequence {}, block {}, cell {}, {} cells scanned)",
             found ? std::string_view{"stored"} : std::string_view{"no"},
             count,
             stats.sequence,
             stats.block,
             stats.cell,
             stats.scanned);

    auto const t0      = Clock::now();
    auto const written = Counter::store(count + 1);
    auto const took    = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0);
    if(written) {
        UC_LOG_I("12_flash: stored {} as sequence {} in block {} cell {}{} ({})",
                 count + 1,
                 written->sequence,
                 written->block,
                 written->cell,
                 written->erased ? std::string_view{", erased the block first"}
                                 : std::string_view{""},
                 took);
    }
    judge(written.has_value(), "store");

    Counter::forget();   // mount again: read the cell from the flash
    judge(Counter::load() == std::optional<std::uint32_t>{count + 1}, "read back after forget");

    auto const firstWord = Kvasir::Memory::load<std::uint32_t>(0x0800'0000);
    auto const refused   = OverImage::store(1);
    judge(!refused && refused.error() == Kvasir::Flash::CellError::overlapsImage
            && Kvasir::Memory::load<std::uint32_t>(0x0800'0000) == firstWord,
          "region over the image refused");

    UC_LOG_I("FLASH|DONE|ok={}|fail={}", ok, fail);

    Kvasir::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Board::LedGreen{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
