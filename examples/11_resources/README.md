# 11_resources

The chip_stm32f413 drivers as Startup resources, and the instance table behind them. Every check is a compile error
naming the resource, always on (no flag); this image is the list that passes them. The conflicts they refuse are
must-fail cases of the chip's conformance tree (below).

## What it shows

- **Pins are provided by their MODER write** (`chip/Io.hpp`, `Startup::ResourceOfAction`, RM0430 Rev 8 7.4.1): every
  pin action ends in the pin's 2-bit MODER field, so whoever configures a pin owns it - two Startup entries that
  configure one pin do not build ("Io pin 2.13"). No declaration anywhere.
- **`Exti::Line` provides its EXTI line** (`ExtiLineTag`): one line listens to one port (SYSCFG_EXTICRx, RM0430
  8.2.3-8.2.6), so PA4 and PB4 as two lines would rewrite EXTICR and run both callbacks on every edge.
- **Timers by (TIMx, PSC, ARR)** (`Timer::TimerTag`, merge when equal): `HW::FanPwm` (TIM3 CH2, 25 kHz) and `FanTick`
  (a `Timer::Tick` on TIM3 at 25 kHz) compute the same PSC and ARR and share the timer; another rate on TIM3, or
  a Tick on TIM2 next to the `Timer::Counter`, does not build. **Channels** (`TimerChannelTag`, (TIMx, channel)) are
  exclusive.
- **ADC1 has one owner** (`Hal::Owns<ADC1>` on `Adc::Single`): a second one would rewrite the single regular sequence
  (SQR3.SQ1), and the first one's `read()` would convert the second one's channel.
- **Bus clocks**: `HW::ClockSettings` says `using Provides = ClockTree::Provides;` (ProcessorClock, ClkApb1/2,
  ClkTim1/2), every driver claims the clock it computed its dividers from at that rate. A driver handed another
  `ClockTree`, or a ClockSettings without the line, does not build.
- **The instance table** (`chip/Instances.hpp`, host test `chip_stm32f413/tests/instances_test.cpp`): the bus of each
  instance (RM0430 Table 1), `Rcc::OnBus` rows that check the enable bit is in that bus's RCC_APBxENR, and the SPI
  limits of DS11581 Rev 7 Table 67 per supply and direction (`Chip::spiMaxSckHz`; static_asserts at the top of
  main.cpp: SPI1/SPI5 receive at most 42 MHz at 2.7-3.6 V, SPI2/3 25 MHz). `ClockTree::pclkHz<Bus>`,
  `timerHz<Bus>` and `supply` are what the drivers read their clock from.

Peripherals: only what the firmware itself drives - the fan PWM (PB5), its tach (PB4), the input ADC (PA1), the
DEBUG USART (PB6/PB7). The fan runs at 300 permille. Nothing on X2.

## Expected log

`resources_sanitize` (the ticks are the merged TIM3 update interrupt, 25000 +-1 a second; the tach edges and vin
depend on the fan and the input voltage, vin 0xffff = no end of conversion):

```
11_resources: supply from2V7, APB1 50000000 Hz (timers 100000000 Hz), APB2 50000000 Hz (timers 100000000 Hz)
USART1 at 50000000 Hz, SPI1 at 50000000 Hz (SCK 1562500 Hz, at most 42000000), TIM3 at 100000000 Hz: PSC 0 ARR 3999
ticks/s 25000 tach edges/s <edges> vin <counts> counts
ticks/s 25000 tach edges/s <edges> vin <counts> counts
ticks/s 25000 tach edges/s <edges> vin <counts> counts
RESOURCES|DONE
```

The first two lines are the program's constants. Not run on the board yet (plans/refactor_analysis/sam_board_runs.md).

## What does not compile

`chip_stm32f413/tests/conformance/resources_must_fail.cpp` is this list on the same clock tree (8 MHz crystal, 100 MHz,
APB1/APB2 50 MHz) with the chip's drivers; `RESOURCES_FAIL=<n>` adds one entry, and the conformance tree's ctest
`resources_must_fail_<n>` (both compilers, in the chip's CI) checks that it fails with (clang, the `static_assert` text):

| n | the conflict | error |
|---|---|---|
| 1 | a second `Exti::Line` on PA4 (line 4, like the tach's PB4) | `a hardware resource is provided (configured, owned) by two peripherals: EXTI line 4 - Kvasir::Exti::Line<...>` |
| 2 | a struct that configures the LED pin (PC13) again | `... provided ... by two peripherals: Io pin 2.13 - Extra` |
| 3 | `Timer::Pwm` on TIM3 channel 1 at 1 kHz | `... provided ... by two peripherals: timer (TIMx, PSC, ARR) 3.1.49999 - Kvasir::Timer::Pwm<...>` |
| 4 | `Timer::Pwm` on TIM3 channel 2 again (PC7) | `... provided ... by two peripherals: timer channel (TIMx, channel) 3.2 - Kvasir::Timer::Pwm<...>` |
| 5 | `Timer::Tick` on TIM2 (the `Counter`'s) | `... provided ... by two peripherals: timer (TIMx, PSC, ARR) 2.0.99999 - Kvasir::Timer::Tick<...>` |
| 6 | a second `Adc::Single` | `... provided ... by two peripherals: peripheral block at 0x40012000 - Kvasir::Adc::Single<...>` |
| 7 | a USART6 computed from `ClockTree<8 MHz, 84 MHz>` | `a peripheral claims a hardware resource nothing in any Startup list provides: Kvasir::Clocks::ClkApb2 84000000 - Kvasir::Usart::Port<...>` |
| 8 | a ClockSettings without `Provides` | `... nothing in any Startup list provides: Kvasir::Clocks::ClkApb2 50000000 - Kvasir::Usart::Port<...>` |
| 9 | an `Rcc::OnBus` row with SPI1's APB2 enable on APB1 | `this enable bit is not in the RCC_APBxENR of the instance's bus (RM0430 6.3.15/6.3.16)` |
