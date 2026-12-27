# psu302

The firmware of the 302 PSU channel module - a linear lab supply channel, 0-32 V / 0-5 A, STM32F413RG
- on Kvasir. It replaces the board's STM32CubeMX bring-up firmware (`~/repos/302_psu`, "hw_test")
and its PC tool (`old_bare/104_psucontrol`); the hardware is `old_bare/208_linear_powersupply`
(EAGLE), the design is described in `old_bare/402_master_psu`.

## What the board does, and what the firmware does

The analog loop regulates: an error amplifier per loop (voltage, current), diode-ORed into the
pass darlingtons. The firmware sets the two targets and watches:

- **Setpoints**: two LTC2641-16 DACs (SPI2, SPI3), 18 bits from 16 by a four-phase dither at 50 kHz
  (TIM13, `src/app/Dither.hpp`), filtered by the RC in front of the error amplifiers.
- **Measurements**: two LTC2401 24-bit ADCs (SPI1, SPI5), a conversion every 160 ms; the
  unregulated input (ADC1); CC/CV from the LT6700 comparators.
- **Output**: two latching relays (output, sense), 5 ms coil pulses (`src/app/RelaySequencer.hpp`).
- **Heat**: TC74 heatsink sensor (I2C3), 4-pin fan (TIM3 PWM, tach on EXTI4), the PC tool's fan
  curve now on the board (`src/app/FanCurve.hpp`); over 80 degC or no sensor reading: output off.
- **Calibration**: five factors in ppm, defaults from the PC tool, stored in flash sector 11.
- **Host link**: `src/app/Protocol.hpp` (aglio frames) on USART1 (DEBUG header X3, 115200) and over
  the probe (uc_log's duplex channel "control"). `host/psu302ctl` is the command line end,
  `tui/psu302_tui` the screen (`just tui`).

All decisions are `src/app/Controller.hpp`, host-tested; `src/main.cpp` only moves data between it
and the hardware.

## Build, test, flash

```
just build-all              # the firmware and the examples, all four variants (warning = failure)
just test                   # the host tests (tests/): dither, scaling, fan curve, relays, calibration, protocol, controller, tui model
just flash psu302           # psu302_release_log over the J-Link (just probe=<nickname or serial> ... names it once)
just log psu302             # uc_log_printer
cmake -S host -B build/host -G Ninja && cmake --build build/host
build/host/psu302ctl /dev/ttyUSB0 status
build/host/psu302ctl build/rtt_log/psu302_release_log/duplex.0.sock set 12 0.5
build/host/psu302ctl build/rtt_log/psu302_release_log/duplex.0.sock on
```

## The remote control (tui/)

`just tui` builds `psu302_tui` into `build_tui/` on first use (RTXUI v0.1.4, as uc_log_printer's window has it) and
connects to the duplex socket of whichever `just log psu302` runs (`build/rtt_log/psu302_<variant>/duplex.0.sock`);
`just tui /dev/ttyUSB0` takes the DEBUG header's UART instead. It shows the last Status (measured and set V/I, CC/CV,
the output relay, input voltage, the pass stage's dissipation, heatsink, fan, faults), the calibration once the board
has reported it, the board's last answer, and the link: no socket / nobody answers / connected but silent / live. It
reconnects by itself when the printer or the board goes away and comes back.

Keys: `o` output on, `x` or space output off, `v` / `i` voltage / current setpoint, `f` fan (auto or per mille), `k`
calibration (five ppm factors), `S S` store it to flash, `g` ask for a Status, `q` quit. An entry takes digits until
Enter sends it, Esc cancels. The buttons under the boxes do the same with the mouse (store: two clicks); Tab or the
arrows move the focus between them, Enter presses the focused one.

```
just tui --dump set=12,0.5 on seconds=3     # no screen: the commands, then every report as a line, for scripts
just tui --dump on until='^status out=1'    # ... until the first line that matches (several: in order)
just tui --render 100x30 until='^status '   # the screen once, as text (keys='v5\r', click='[o] output ON' drive it)
just tui-test                               # psu302_tui --dump and --render against psu302_fake, no hardware
build_tui/psu302_fake build_tui/x.sock      # the fake board alone: the firmware's Controller behind a socket
```

`psu302_fake` is App::Controller, built for the host, behind a unix socket that behaves like the printer's: a Status
every second, the replies to commands, a simulated output into a 10 ohm load (`load=`), a 24 V input, a heatsink that
warms. SIGUSR1 halts it and lets it run again, SIGUSR2 resets it.

## Examples (the bring-up order)

One chip feature each, `examples/NN_name/` with a README ("What it shows", "Expected log"). On a
new board run them in this order before the firmware:

| | main | |
|---|---|---|
| 01 | `blink` | linker script, vectors, clock tree, GPIO, RTT log, reset cause |
| 02 | `timer_tick` | TIM13 at 50 kHz (the dither rate) against SysTick |
| 03 | `fan` | TIM3 PWM, EXTI tach, TIM2 microsecond counter |
| 04 | `usart_echo` | USART1 on the DEBUG header |
| 05 | `spi_adc` | the LTC2401 reads (SPI1/SPI5 receive) and their decode |
| 06 | `i2c_temp` | the TC74 (and which address it answers at) |
| 07 | `adc_vin` | ADC1 on the unregulated input |
| 08 | `watchdog` | the IWDG and the "iwdg" reset cause |

## State (2026-10-02)

Built warning-free (all variants), host tests green with gcc and clang. **Nothing has run on the
board yet.** Open for the first board session, in psu302/CLAUDE.md as they are answered:

- which address the TC74 answers at (schematic: TC74A1 = 0x49; hw_test read 0x48)
- the DAC CS timing at 25 MHz on a scope (the code waits for TXE then BSY = 0 before CS rises)
- the dither ISR's cost (DWT cycle count) and the regulation with the dither on
- V/I readback against a DMM at three points; the calibration factors re-checked
- the relay mapping (hw_test drove PC1 to switch the output on - the schematic says PC0)

Changed on the way, against the old firmware and tool:
- the ADC over-range case (SIG = 1, EXR = 1) was read as a small positive value by the PC tool; it
  is above full scale (kvasir_devices `Ltc2400::decode`)
- APB2 runs at 50 MHz, not 100: a receiving SPI master needs APB2 <= 84 MHz (errata ES0372 2.14.4)
- the DAC chip select rises only after the frame has left (hw_test: 26 NOPs, probably too short)
- the fan's pwm range check in the old frame parser (`(buf[5]<<8)&buf[6]`) is gone with the frame
- the input-voltage factor uses the true divider ratio; the default is the PC tool's factor
  converted (1.005731 instead of 1.053 x the wrong ratio)

The firmware images are not built in CI yet (needs the `kvasirio/stm32f413` docker image, which
needs `chip_stm32f413` on GitHub). The repository has no commit yet: the git version header warns
"git not found" until the first one.
