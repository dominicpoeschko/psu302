#pragma once
// The image's config header: what the libraries look up by uc_log::Tag::User - the log sink and the log clock, both
// complete - and the clock tree the log clock is derived from (HWConfig.hpp's ClockSettings programs it). uc_log/uc_log.hpp includes it first (UC_LOG_CONFIG_HEADER, set by target_configure_kvasir for
// src/kvasir_config.hpp), so every TU that logs sees the same specialisations before any log line. Never include
// uc_log/uc_log.hpp here, directly or through another header (that is a named #error).

#include "uc_log/LogClock.hpp"
#include "uc_log/RttLog.hpp"

namespace uc_log {
// Always written, never gated on DHCSR.C_DEBUGEN: the printer closes and reopens its J-Link session
// after a reset or flash, the bit is clear for up to ~85 ms after boot, and a gated backend dropped
// every line of that window (2026-10-06, kvasir-printer). Skip mode keeps a board without a printer
// running: a full ring drops lines, it never waits.
// A record from an ISR is written with interrupts masked (IsrPolicy::MaskedRecord), so ISRs at
// different priority levels share the ISR buffer (as water_mix). The time-critical ISRs here (the
// DAC dither tick) never log. "control": app/Protocol.hpp over the probe (src/Link.hpp);
// uc_log_printer puts it on a socket, duplex.0.sock.
template<>
struct ComBackend<uc_log::Tag::User>
  : public uc_log::RttLog<uc_log::AlwaysAttached,
                          uc_log::Rings<1024, 256>,
                          DuplexChannels<DuplexChannelConfig<"control", 256, 128>>,
                          IsrPolicy::MaskedRecord> {};
}   // namespace uc_log

#include "chip/Rcc.hpp"

#include <cstdint>
#include <kvasir/Log/SystickLogClock.hpp>

namespace HW {
namespace Board {
    inline constexpr std::uint32_t crystalHz
      = 8'000'000;   // Q1, ABM3B 8 MHz (the rest of the board: Board.hpp)
}   // namespace Board

// 8 MHz crystal -> PLL M 4, N 100, P 2 -> 100 MHz SYSCLK = HCLK; APB1 50 MHz, APB2 50 MHz as the
// board's first firmware ran it: the ADCs are read by SPI1/SPI5 masters on APB2, and a receiving
// SPI master needs APB2 <= 84 MHz (errata ES0372 Rev 8 2.14.4). The timers on APB2 still get 100
// MHz (TIMPRE: x2 when APB is divided). The board runs from 3.3 V (LT3063): 2.7-3.6 V, 3 flash
// wait states. Solved here, once: the log clock (SysTick) runs from the HCLK it reaches.
using ClockTree = Kvasir::Rcc::
  ClockTree<Board::crystalHz, 100'000'000, Kvasir::Rcc::Supply::from2V7, false, false, 50'000'000>;
static_assert(ClockTree::pll.m == 4 && ClockTree::pll.n == 100 && ClockTree::pll.p == 2,
              "the PLL hw_test ran with (CubeMX: M 4, N 100, P 2)");
static_assert(ClockTree::waitStates == 3);

static constexpr auto clockSpeedValue = ClockTree::hclkHz;

using SystickClock = Kvasir::Log::SystickLogClock<clockSpeedValue, 20>;
}   // namespace HW

namespace uc_log {
template<>
struct LogClock<uc_log::Tag::User> : public HW::SystickClock {};
}   // namespace uc_log
