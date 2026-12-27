#pragma once
// The 302 PSU channel module: STM32F413RGT6 (LQFP64, IC10), 8 MHz crystal Q1. Pins from the EAGLE
// schematic (old_bare/208_linear_powersupply.git, linear_powersupply.sch) and the CubeMX project
// the board was brought up with (~/repos/302_psu, hw_test.ioc). Alternate functions from DS11581
// Rev 7 Table 12 "STM32F413xG/H alternate functions" (PDF pages 66-72), each one checked there.
#include "chip/Io.hpp"

#include <cstdint>
#include <string_view>

namespace HW { namespace Board {
    using namespace Kvasir::Io;

    inline constexpr std::string_view name = "302 PSU channel module (STM32F413RG)";

    // CrystalHz (Q1, 8 MHz): kvasir_config.hpp, beside the clock tree solved from it.

    // LEDs, active high (hw_test: LED_GREEN, LED_RED).
    using LedGreen = decltype(makePinLocation(portC, pin13));
    using LedRed   = decltype(makePinLocation(portC, pin14));

    // Latching relays, a 5 ms pulse on one coil (each coil through a BSS316, gate pulled low).
    // K1 (ADW1212HLW) switches the output, K2 (G6SK-2F) the voltage sense between the SENSE+
    // terminal and the inside of the output relay. The schematic has PC0 = set and PC1 = reset of
    // K1; the board's own TODO says those two are swapped ("power relay reset set vertauschen"),
    // and the working firmware drives PC1 to switch the output on - its mapping is used here.
    using RelayPowerReset  = decltype(makePinLocation(portC, pin0));
    using RelayPowerSet    = decltype(makePinLocation(portC, pin1));
    using RelaySignalReset = decltype(makePinLocation(portC, pin2));
    using RelaySignalSet   = decltype(makePinLocation(portC, pin3));

    // CC / CV: LT6700-2 comparators on the error amplifiers, open drain with 100k pull-ups to
    // 3V3 (R30, R31); 1 = that loop is in control.
    using cc = decltype(makePinLocation(portD, pin2));
    using cv = decltype(makePinLocation(portC, pin11));

    // UNREGULATED_SENSE: the raw DC through 100k / 4.7k (R8, R9) into ADC1_IN1.
    using UnregulatedSense = decltype(makePinLocation(portA, pin1));

    // Voltage ADC IC23 (LTC2401) on SPI1, receive only: SCK PA5 (AF5), SDO PA6 (AF5, MISO), CS
    // PA4, F0 PA7 (held high: the ADC's internal oscillator, 50 Hz rejection).
    using VAdcCs                = decltype(makePinLocation(portA, pin4));
    using VAdcSck               = decltype(makePinLocation(portA, pin5));
    using VAdcSdo               = decltype(makePinLocation(portA, pin6));
    using VAdcF0                = decltype(makePinLocation(portA, pin7));
    inline constexpr int vAdcAf = 5;   // SPI1 on PA5/PA6

    // Current ADC IC22 (LTC2401) on SPI5: SCK PB0 (AF6), SDO PA12 (AF6), CS PB1, F0 PA11.
    using IAdcCs                = decltype(makePinLocation(portB, pin1));
    using IAdcSck               = decltype(makePinLocation(portB, pin0));
    using IAdcSdo               = decltype(makePinLocation(portA, pin12));
    using IAdcF0                = decltype(makePinLocation(portA, pin11));
    inline constexpr int iAdcAf = 6;   // SPI5 on PB0/PA12

    // Voltage DAC IC25 (LTC2641-16) on SPI2: CS PB12, SCLK PB13 (AF5), DIN PB15 (AF5, MOSI).
    using VDacCs                = decltype(makePinLocation(portB, pin12));
    using VDacSclk              = decltype(makePinLocation(portB, pin13));
    using VDacDin               = decltype(makePinLocation(portB, pin15));
    inline constexpr int vDacAf = 5;   // SPI2 on PB13/PB15

    // Current DAC IC24 (LTC2641-16) on SPI3: CS PA15, SCLK PC10 (AF6), DIN PC12 (AF6, MOSI).
    using IDacCs                = decltype(makePinLocation(portA, pin15));
    using IDacSclk              = decltype(makePinLocation(portC, pin10));
    using IDacDin               = decltype(makePinLocation(portC, pin12));
    inline constexpr int iDacAf = 6;   // SPI3 on PC10/PC12

    // Heatsink sensor IC29 (TC74A1-3.3) on I2C3: SCL PA8 (AF4), SDA PC9 (AF4); 220R series,
    // 4.7k pull-ups (R77, R78).
    using TempScl               = decltype(makePinLocation(portA, pin8));
    using TempSda               = decltype(makePinLocation(portC, pin9));
    inline constexpr int tempAf = 4;   // I2C3 on PA8/PC9

    // Fan (Intel 4-pin, X6): tach PB4 (10k pull-up R85), PWM PB5 = TIM3_CH2 (AF2), 220R.
    using FanSense                = decltype(makePinLocation(portB, pin4));
    using FanPwm                  = decltype(makePinLocation(portB, pin5));
    inline constexpr int fanPwmAf = 2;   // TIM3 on PB5

    // X3 "DEBUG": USART1, 3.3 V TTL, not isolated. TX PB6, RX PB7 (AF7).
    using DebugTx                = decltype(makePinLocation(portB, pin6));
    using DebugRx                = decltype(makePinLocation(portB, pin7));
    inline constexpr int debugAf = 7;   // USART1 on PB6/PB7

    // ISO1050 isolated CAN transceiver (IC30), X5: CAN1 RX PB8, TX PB9 (AF8). No termination on
    // the board.
    using CanRx                = decltype(makePinLocation(portB, pin8));
    using CanTx                = decltype(makePinLocation(portB, pin9));
    inline constexpr int canAf = 8;   // CAN1 on PB8/PB9
}}   // namespace HW::Board
