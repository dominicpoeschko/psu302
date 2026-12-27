#pragma once
// The clock settings, the log and the Startup pieces every psu302 main shares. The clock tree is
// solved in kvasir_config.hpp, the board's pins are in Board.hpp.

// uc_log.hpp reads kvasir_config.hpp (log sink, log clock) before anything else; every other header in
// any order.
#include "uc_log/uc_log.hpp"
//
#include "Board.hpp"
#include "chip/ClockRecovery.hpp"
#include "chip/chip.hpp"

using Clock = HW::SystickClock;

namespace HW {
using ComBackend = uc_log::ComBackend<uc_log::Tag::User>;

struct ClockSettings {
    // What coreClockInit programs, as Startup resources: every driver claims its bus clock at the
    // rate it computed from, so a driver on another tree does not build (chip/Clocks.hpp).
    using Provides = ClockTree::Provides;

    static void coreClockInit() { ClockTree::init(); }

    static void peripheryClockInit() {}
};

// A crystal that did not start in coreClockInit leaves the board on the 16 MHz HSI (Rcc::initResult()); this
// Hook::MainLoop entry switches to the PLL once the HSE runs (chip/ClockRecovery.hpp). Every main lists it.
using ClockRecovery = Kvasir::Rcc::Recovery<ClockTree, Clock>;

struct LedPinConfig {
    static constexpr auto initStepPinConfig
      = list(makeOutput(Board::LedGreen{}), makeOutput(Board::LedRed{}));
};

}   // namespace HW
