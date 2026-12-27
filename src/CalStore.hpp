#pragma once
// The calibration record (app/CalRecord.hpp) in flash sector 11. The linker script
// (linker/app.ld) keeps the image out of that sector and puts nothing in it - a J-Link download
// erases only the sectors its image covers, so flashing a new firmware keeps the calibration.
#include "app/CalRecord.hpp"
#include "chip/Flash.hpp"
#include "kvasir/Register/Memory.hpp"

#include <array>
#include <cstdint>
#include <optional>

namespace CalStore {

inline constexpr std::uint32_t address = 0x080E'0000;
inline constexpr auto          sector  = Kvasir::Nvm::sectorAt(address);
static_assert(sector.number == 11,
              "linker/app.ld's eeprom region is sector 11");

inline std::optional<App::Scaling::Calibration> load() {
    std::array<std::uint32_t, App::CalRecord::words> w{};
    Kvasir::Memory::loadWords(address, w.data(), w.size());
    return App::CalRecord::decode(w);
}

/// Erase the sector and write the record: up to 2 s with every flash read stalled (Flash.hpp).
inline bool store(App::Scaling::Calibration const& cal) {
    if(!Kvasir::Nvm::eraseSector(sector.number)) { return false; }
    App::CalRecord r{};
    r.cal        = cal;
    auto const w = r.toWords();
    if(!Kvasir::Nvm::program(address, w)) { return false; }
    auto const back = load();
    return back && *back == cal;
}

}   // namespace CalStore
