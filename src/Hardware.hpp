#pragma once
// Every peripheral the firmware uses, configured for this board (Board.hpp).
#include "HWConfig.hpp"
//
#include <atomic>
#include <chip/Adc.hpp>
#include <chip/I2c.hpp>
#include <chip/Spi.hpp>
#include <chip/Timer.hpp>
#include <chip/Usart.hpp>
#include <kvasir/Devices/SPI/chips/Ltc2641.hpp>

namespace HW {

// The LTC2401 ADCs: SPI1 (V) and SPI5 (I), receive only, SCK at most 2 MHz (LTC2401 fESCK).
using VAdcBus = Kvasir::Spi::Master<ClockTree,
                                    1,
                                    Kvasir::Spi::Config{.maxHz = 2'000'000},
                                    Board::VAdcSck,
                                    Board::VAdcSdo,
                                    Kvasir::Io::NotUsed<>,
                                    Board::vAdcAf>;
using IAdcBus = Kvasir::Spi::Master<ClockTree,
                                    5,
                                    Kvasir::Spi::Config{.maxHz = 2'000'000},
                                    Board::IAdcSck,
                                    Board::IAdcSdo,
                                    Kvasir::Io::NotUsed<>,
                                    Board::iAdcAf>;

// The LTC2641-16 DACs: SPI2 (V) and SPI3 (I), write only, 16-bit frames at 25 MHz (the most SPI2/3
// do, DS11581 Table 67; the DAC takes 50 MHz).
using VDacBus = Kvasir::Spi::Master<ClockTree,
                                    2,
                                    Kvasir::Spi::Config{.maxHz = 25'000'000, .frameBits = 16},
                                    Board::VDacSclk,
                                    Kvasir::Io::NotUsed<>,
                                    Board::VDacDin,
                                    Board::vDacAf>;
using IDacBus = Kvasir::Spi::Master<ClockTree,
                                    3,
                                    Kvasir::Spi::Config{.maxHz = 25'000'000, .frameBits = 16},
                                    Board::IDacSclk,
                                    Kvasir::Io::NotUsed<>,
                                    Board::IDacDin,
                                    Board::iDacAf>;

// The TC74 heatsink sensor on I2C3, 50 kHz (TC74 fSMB is 100 kHz at most).
using TempBus
  = Kvasir::I2c::Master<ClockTree, 3, 50'000, Board::TempScl, Board::TempSda, Board::tempAf>;

// The DEBUG header: the host protocol at 115200.
using Debug
  = Kvasir::Usart::Port<ClockTree, 1, 115'200, Board::DebugTx, Board::DebugRx, Board::debugAf>;

// The unregulated input.
using Vin = Kvasir::Adc::Single<ClockTree, 1, Board::UnregulatedSense>;

// The fan: 25 kHz PWM (Intel 4-pin), the tach timed in microseconds.
using FanPwm = Kvasir::Timer::Pwm<ClockTree, 3, 2, 25'000, Board::FanPwm, Board::fanPwmAf>;
using Micros = Kvasir::Timer::Counter<ClockTree, 2, 1'000'000>;

// The plain GPIOs: chip selects idle high, F0 high (the LTC2401's internal oscillator, 50 Hz
// rejection), relay coils off, CC/CV inputs (the board pulls them up).
struct Pins {
    static constexpr auto initStepPinConfig = list(makeOutputInitHigh(Board::VAdcCs{}),
                                                   makeOutputInitHigh(Board::IAdcCs{}),
                                                   makeOutputInitHigh(Board::VAdcF0{}),
                                                   makeOutputInitHigh(Board::IAdcF0{}),
                                                   makeOutputInitHigh(Board::VDacCs{}),
                                                   makeOutputInitHigh(Board::IDacCs{}),
                                                   makeOutput(Board::RelayPowerSet{}),
                                                   makeOutput(Board::RelayPowerReset{}),
                                                   makeOutput(Board::RelaySignalSet{}),
                                                   makeOutput(Board::RelaySignalReset{}),
                                                   makeInput(Board::cc{}),
                                                   makeInput(Board::cv{}),
                                                   makeOutput(Board::LedGreen{}),
                                                   makeOutput(Board::LedRed{}));
};

// The setpoints the dither ISR writes: 18-bit codes.
inline std::atomic<std::uint32_t> voltageCode18{0};
inline std::atomic<std::uint32_t> currentCode18{0};

}   // namespace HW
