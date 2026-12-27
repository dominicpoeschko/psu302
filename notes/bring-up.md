# Bring-up and the examples

## The probe on the bench hub

- 2026-10-06: EDU on the 8-port bench hub (`5-2.3`) re-enumerated ~20 times in 25 min (journalctl -k:
  `usb 5-2.3: USB disconnect`), each a `JLINK_IsHalted: -1` in the printer; flashes still went through. Probes are
  stable on the StarTech card (bus 3) - kvasir-bench.

## Bring-up 2026-10-06

- Bring-up 2026-10-06, sanitize images via a printer, 0 UB each:
  - 01_blink: boot line, ticks every 500 ms; HSE starts, PLL 100 MHz (RCC_CR 0x03037F83, PLLCFGR 0x25401904, CFGR
    0x900A, FLASH_ACR 0x703). Line said `clock init notRun` (`Rcc::lastInit`, wiped by .bss init); since the fix it
    reads RCC back (`Rcc::initResult()`): `ok`.
  - 02_timer_tick 50000 ticks/s (+-1 at the second boundary); 06_i2c_temp **TC74 at 0x48** (0x49 nacks), 26 degC;
    07_adc_vin 1004-1005 counts = 809 mV at PA1 = ~18.1 V unregulated by `Scaling::inputMillivolts` (bench feed
    unconfirmed); 08_watchdog "reset cause: iwdg" after 5 s.
  - 03_fan (fan on X6): 0/300/600/1000 permille -> ~1050/1155/1510/2085 rpm (2 edges a turn; ~1050 at 0). Before the
    fix 0 edges at every duty though PB4 toggled: EXTI had no clock (RCC_APB2ENR.EXTITEN, missing from ST's SVD -
    kvasir-chip-sam), so `src/main.cpp`'s tach was dead too.
  - 05_spi_adc: both LTC2401s answer, a V and an I frame every ~170 ms, -400..-1100 counts of 2^28 output off (-6..-17
    uV). "SDO stayed low after the frame" on every other frame was the check: SDO read on RXNE, before the 32nd falling
    SCK edge + tKQ (200 ns, LTC2401 data sheet) - now `waitIdle()` first, in the example AND `src/main.cpp` `readAdc`
    (which refused those frames).
  - I2C3 latched BUSY at every boot, both lines high (SR2 0x0002, PA8/PC9 IDR 1): first transfer waited 40 ms, failed
    `busy`. Fixed in chip_stm32f413 `I2c::Master::preEnableRuntimeInit` (SWRST after pin setup).
- CAN since 2026-10-06: chip_stm32f413 `chip/Can.hpp` (polled bxCAN1), 09_can vs the candleLight (`can0`, 500 kbit/s):
  0x302 every 500 ms on the host, host 0x123 echoed as 0x124, TEC/REC 0, 0 UB. Host side Python (`socket.AF_CAN`, as
  psu_hmi). An unacknowledged host frame (board not on the bus yet) leaves the adapter ERROR-PASSIVE a while - its own
  counter, not the board's.

## Later examples: BootGuard, ClockRecovery, resources

- 10_boot_guard (2026-10-18, refactor 0.3): SDK BootGuard on the STM32 via `PM::resetKind()`, plus latched
  `resetCause()` (guard reads first, boot report must still say the real cause). Built every variant (clang + gcc),
  **not run yet** - owed with the SAM batch (plans/refactor_analysis/sam_board_runs.md, step 13):
  `RESETKIND|DONE|ok=3|fail=0`, hang boot says `reset cause: iwdg`. Since 0.3 every psu302 image is +4..32 B .text (the
  latch; one RCC_CSR load instead of seven). After the run write the measured flash-reset cause (pin or software) here
  and in kvasir-chip-sam.
- Every main lists `HW::ClockRecovery` since 2026-10-21 (refactor 132, HWConfig.hpp; chip_stm32f413
  `chip/ClockRecovery.hpp`): a crystal that did not start at boot is switched to at run time once it runs - no latch.
  01_blink drops to HSI at tick 4 on purpose and shows the switch back (README; run owed, sam_board_runs 132).
- 11_resources (2026-10-19, refactor 4.11): chip's Startup resources (pins by MODER, EXTI lines, timers by (TIMx, PSC,
  ARR) - the TIM3 Tick merges with the fan PWM -, channels, ADC1 owner, bus clocks) and the instance table. Built clang
  + gcc, **not run** (sam_board_runs.md step 72). Its nine must-fail cases moved to the chip's conformance tree
  2026-10-21 (refactor 131: `chip_stm32f413/tests/conformance/resources_must_fail.cpp`, ctest
  `resources_must_fail_<n>`, both compilers, chip CI); the example has no fail switch any more. Since 4.11 compile
  errors in every image, no flag: `HW::ClockSettings` must keep `using Provides = ClockTree::Provides;`, and **adding
  `HW::LedPinConfig` to `src/main.cpp`'s list next to `HW::Pins` fails ("Io pin 2.13")** - both configure PC13/PC14.
  09_can lists the bus, whose `Hook::MainLoop` entry (`Can::Bus::turn()`, dominic 2026-10-19) retries an init without
  INAK (1 s, doubling to 10 min); whether an X5 without its 5 V blocks INAK is unknown (owed run, step 72).

## What chip_stm32f413 said about this board

- **What chip_stm32f413 said about this board until 2026-10-21** (refactor step 130 took it out of the library, R4;
  library comments keep the RM reason): `Spi.hpp`'s SCK pull-down in modes 0/1 = the LTC2401s (high SCK at their
  power-on reset or a CS fall selects "internal SCK mode"); its Unbounded SPI waits = the TIM13 dither tick's old
  `while(!txEmpty()) {}` byte for byte; `Timer.hpp`'s UG-after-URS order = the dither-tick hang (below); `Rcc.hpp`'s
  "result variable reads not run" = 01_blink's `clock init notRun`; `I2c.hpp`'s BUSY latch = I2C3 on PA8/PC9, 40 ms;
  `tests/clock_math_test.cpp`'s PLL (8 MHz crystal, M 4, N 100, P 2, Q 5) = the board's CubeMX project, its 50 kHz the
  DAC tick, its 25 kHz (`pwm`, was `fan`) the fan PWM.

## The firmware's first run

- psu302 ran 2026-10-06 (sanitize, 0 UB) after one fix: it never reached main() - TIM13 dither tick fired at Startup's
  NVIC enable (UIF from a UG before URS, kvasir-registers) and spun in `Spi::waitIdle` on a still disabled SPI. Now:
  boot, "no calibration in flash: the defaults", TC74 0x48, status once a second (output off: vout/iout offsets
  -50..-170 uV / -20..-50 uA, vin 18.1 V, 27 degC, fan ~1050 rpm at 0 permille); `just tui --dump` reads it over the
  duplex channel ("link live").
