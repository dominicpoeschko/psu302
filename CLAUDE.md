# psu302: notes for Claude

**Bench tests paused 2026-10-08 - resume from `../plans/psu302_bench_tests/STATUS.md`** (next steps, bench state,
uncommitted work).

This firmware's lab notebook (bench-wide rules: kvasir_work/CLAUDE.md; chip: kvasir-chip-sam/stm32.md). Add what you
learn here, dated, same turn.

## Notes

- [notes/bring-up.md](notes/bring-up.md) - the 2026-10-06 bring-up example by example (01_blink .. 09_can), the fixes it took (EXTI clock, I2C3 BUSY, LTC2401 SDO, TIM13 UG/URS hang), 10_boot_guard, ClockRecovery, 11_resources, what chip_stm32f413 said about this board. Read before running an example or changing the chip package for this board.
- [notes/calibration.md](notes/calibration.md) - the calibration runs (cal_voltage, cal_current, cal_vin, the stored factors), drift with heatsink temperature, load and line regulation, dropout, the one-hour soak, instrument traps (DL3021A, DMM6500, tui --dump) and the scope's ground loop. Read before calibrating or a DC accuracy measurement.
- [notes/output-protection.md](notes/output-protection.md) - relay switching spikes and RelaySequencer::setpointLive, latched relays at power-up, the power-fail check (inputLow, urgentOff), real mains-off runs, over temperature. Read before changing the relay sequencer, the setpoint path or a fault.
- [notes/noise-and-transients.md](notes/noise-and-transients.md) - output noise (DMM, scope D1, DC input), ripple towards dropout, load transients and hand steps, CV -> CC and back with the IC15 integrator windup and its rework plan. Read before a noise, ripple or transient measurement.

## The board

- Schematic `~/repos/old_bare/208_linear_powersupply.git` (EAGLE `linear_powersupply.sch`, `pin_layout.ioc`, `TODO`);
  thesis `old_bare/402_master_psu.git`. Datasheets `~/datasheeds/spi/LTC2401_LTC2402`, `spi/LTC2641_LTC2642`,
  `i2c/TC74`, `other/LT6700`, `other/LTC6652`; MCU in `mcu/` (kvasir-chip-sam/stm32.md).
- SWD: X4 "FLASH", 2x3 2 mm: 1 3V3, 2 SWDIO, 3 NRST, 4 SWCLK, 5 GND, 6 SWO (PB3); adapter to the J-Link's 20-pin.
  Device `STM32F413RG`. Before a first flash confirm DBGMCU_IDCODE at 0xE0042000 (RM0430 Rev 8 34.6.1; DEV_ID 0x463 =
  F413/423).
- X2 "OUTPUT" (1x4 MSTB; schematic, 2026-10-07): 1 OUT+ (after K1), 2 V_SENSE+ (to K2, 10R R48 to OUT+), 3 V_SENSE-
  (10R R49 to OUT-), 4 OUT- (50 mOhm shunt R46 OUT- to GND). Without remote-sense wires R48/R49 tie sense to output; a
  DMM on 2/3 reads the regulated (sense) voltage, no lead drop.
- X1 "INPUT" (1x2 MSTB) -> LT4320 ideal-diode bridge (4x IPA045 MOSFETs, F1 8 A slow, "R1 30V" across the AC pins = 30 V
  clamp by its value). LT4320 (`~/datasheeds/other/LT4320.*`, Rev B): DC to 60 Hz typical, 9-72 V operating, IN1/IN2
  abs. max -3..80 V, OUTP UVLO 6.2-7.0 V (below: body diodes conduct). DC on X1 works either polarity; limit is the
  clamp: keep DC input <= 25 V.
- USART1 on X3 "DEBUG" (1 GND, 2 RX = PB7, 3 TX = PB6) NOT isolated; CAN (ISO1050, X5) is.
- X5 "CAN" (1x4, 2.54 mm; schematic, 2026-10-06): 1 GND2, 2 CANL, 3 CANH, 4 VDD2. IC30 (ISO1050) bus side powered ONLY
  from pin 4: 4.75-5.25 V, abs. max 6 V, up to 73 mA dominant into 60 ohm, 8-12 mA recessive (ISO1050 data sheet 6.3 /
  supply table, ~/datasheeds/other/ISO1050.*). GND2 isolated from GND; no termination. MCU: CAN1 PB8 RX / PB9 TX (AF8)
  via R82/R83.
- **Never a 1:1 cable between X5 and psu_hmi's J3** (2026-12-29): same order (GND, CANL, CANH), but J3 pin 4 is the panel's
  +12 V input and X5 pin 4 the ISO1050's 5 V (abs. max 6 V). IC30 got 12 V that day (dominic). Seen with 09_can: frames received,
  own ones never on the bus, `lec 5` (sends dominant, reads recessive), bus-off in a loop. Afterwards, X5 unplugged: RXD
  (PB8) stays high against the MCU's pull-down (GPIOB PUPDR 0x4002040C = 0x60100, IDR bit 8), so side 1 still drives.
  **IC30 survived**: with 5.0 V back on pin 4 09_can (sanitize) answered 1500/1500 (0x123 -> 0x124, 0.44 / 0.69 / 2.10 ms),
  TEC/REC 0, 0 UB. The 5 V feed gave a steady 41 mA on a nearly idle bus, the data sheet says 8-12 mA for the chip alone
  (the panel was off the bus by then): IC30 may have taken damage, compare with a healthy one. `lec 5` = pin 4 has no (or a wrong) supply: look there first.
- Supply 2026-10-06: bench transformer 12 or 18 V AC (dominic not sure); 07_adc_vin reads ~18.1 V unregulated = fits 12
  V AC (17 V peak, ~19 V unloaded, minus two bridge diodes), not 18 V AC (~24-26 V): `Scaling::inputMillivolts` looks
  right; a meter on the rectifier output would confirm.

## Probe and log

- Probe `EDU` (serial 261009703; dominic, 2026-10-06) - none since 2026-11-03 (dominic: nothing on the EDU). First contact 2026-10-06: VTref 3.27 V, SW-DP 0x2BA01477,
  DBGMCU_IDCODE 0x10006463 (DEV_ID 0x463, REV_ID 0x1000 = rev A), F_SIZE 1024 KiB, UID 801B800E 3036510F 36303638; old
  image (SP 0x20050000, reset 0x080001B1, PC loop 0x080002C8..0x342). J-Link's connect cleared option-byte write
  protection on that first attach (kvasir-chip-sam); FLASH_OPTCR now 0x7FFFAAED (RDP 0, no WRP, BOR off, WDG_SW).
- `build/` names no J-Link now: `just probe=<name> ...` sets one; with two probes plugged an empty one fails the flash.
- SWD isolator on X4 since 2026-10-07 (dominic; why: ground loop, notes/calibration.md): J-Link 5 V on (`power on perm`), `build/` has
  SWD_SPEED=2000 (3 MHz max through it; kvasir-bench). Printer and `psu302_tui` work through it.
- Trap: after a power-on reset the printer's J-Link reconnect (connect-under-reset fallback, InitTarget -1) left the core
  HALTED in the main loop (pc in Systick::now, no fault; again after one of the mains-off PORs 2026-10-08) - board
  answers nothing until `kvasir_bench.py reset ... --confirm`. Check `status` after every input power cycle.
- **Log lines lost after a printer reset/flash are dropped by this firmware** (2026-10-06 on the Feather, test_examples
  112_late_boot_lines; kvasir-printer/lost-lines.md): `src/HWConfig.hpp`'s ComBackend is gated on `DbgPres` = DHCSR.C_DEBUGEN,
  which the printer's session restart after its own reset clears for tens of ms - lines then are lost (06's "TC74 at"
  at 40 ms). `uc_log::AlwaysAttached` keeps them (skip mode already keeps an unattached board running). Not changed:
  psu302's call.

## Output, faults and the safe state

- **Link loss: output off after 5 s without a host message** (dominic, 2026-10-06; `main.cpp` sets
  `controller.linkTimeout`, TUI sends a Get every second as keepalive). TUI open 10 s keeps it on; one-shot `--dump on`
  + 8 s silence -> off. Since 2026-10-07 linkLost (0x08) latched until next SetEnabled; main.cpp logs fault changes
  ("link lost: no host message for 5 s ...", "faults 0x00 -> 0x08"; also over temperature / sensor missing). Checked on
  board and in controller_test. **A6 repeated 2026-10-07**: `host/bench_safety.py --repeat 20` (5 V, CC 0.3 A): 20/20
  off after 5 s, 0x08 latched, one 'link lost' line each; `bench_relays.py --loads cc:0.5 --repeat 20` (5 V, build of
  commit 3ec6551): 20 on + 20 off, nothing above level + 0.2 V within +-30 ms. 0 UB.
- Output may not be switched on before the first heatsink reading.
- **Safe state is `HW::PsuSafeState`** (src/main.cpp, `Hook::SafeState`, 2026-10-19, refactor 4.2, dominic's Q-4.2-C):
  DAC setpoints to 0 (only once main() ran: `HW::dacsUp`; SPI waits are unbounded before the buses' init) and the output
  relay's reset-coil pulse (>= 20 ms, latched once per boot - the safe state runs 2-3 times per fatal path). Was
  `Fault::Handler<HW::PsuFaultCleanUp>`, which a panic reached only via the bkpt escalation. Built only; run owed
  (sam_board_runs.md).

## Calibration in flash

- **Stored cal falls back to defaults once with the 2026-10-21 image** (refactor step 127c, dominic: no layout version
  words in a product's records): `CalRecord` = magic `C203`, 5 factors, CRC = 7 words (was 8 with a version word), so
  the board's 8-word record fails: "no calibration in flash: the defaults". Restore:
  `just tui --dump off cal=998911,998555,998888,998535,1000880 store`. Nothing tells one image's layout from another's: a
  record passing magic + CRC + `Scaling::plausible` is used.

## Decisions (2026-10-02)

- Wire units are integers (uV, uA, mV, degC, ppm), not mp-units quantities: protocol shared with a host tool without
  mp-units; conversions are exact rationals (`app/Scaling.hpp`).
- LTC2401 reads polled from the main loop with the chip's simple SPI master (`Spi.hpp`): kvasir_devices'
  `Ltc2400::Reader` needs the queued SPI master, which chip_stm32f413 lacks yet. Decode: kvasir_devices'
  (`Ltc2400::decode`).
- TC74: chip's polled I2C master, address probed at boot (0x49, then 0x48).
- psu302 registers kvasir_devices itself (2026-10-18, plans/refactor_analysis 0.20; `CMakeLists.txt` between
  `include(kvasir.cmake)` and `project()`); chip_stm32f413 no longer does. Without that block
  `LIBRARIES kvasir::devices` is an unknown target at configure. Images byte-identical to before (all 40, 4 variants).
- Watchdog 3 s (at the fastest LSI): longer than a 128 KiB sector erase (2 s).

## Host tools (2026-10-06)

- `tui/` (psu302_tui, `just tui`) is the remote control, modelled on water_mix's; `tui/Model.hpp` its testable half
  (tests/tui_model_test.cpp), `host/Frames.hpp` + `host/Transport.hpp` framing and transport shared with psu302ctl.
  Without a board: `just tui-test`, or `build_tui/psu302_fake <sock>` + `just tui <sock>` (README).
- **The tui is RTXUI v0.1.5 since 2026-11-24, v0.1.4 since 2026-11-07** (was FTXUI v7.0.3; dominic: replace FTXUI everywhere): one component
  (`RemoteApp`, main.cpp) whose `refresh()` copies the Link's snapshot into bound strings, on the UI thread (the
  Link's change posts it, ~4 Hz while connected). The screen without a terminal: `just tui --render [socket=PATH]
  [WxH] [until=REGEX | keys=TEXT | click=TEXT ...]` - a HeadlessScreen against the live link, the steps in order
  (`keys='v5\r'`, `click='[o] output ON'`), then the screen as text; exit 1 no link (screen printed anyway), 2 bad
  argument, 3 click text not found. e2e_test.sh checks the screen that way with `RTXUI_STRICT=1` (a template or CSS
  diagnostic aborts). `RTXUI_HEADLESS=130x40 build_tui/psu302_tui <sock> </dev/null` draws only the first frame,
  before the link has anything ("no socket at"): a layout look, not data. Differences from the FTXUI screen: Enter
  at start presses nothing (FTXUI's focused first button switched the output ON); a click on a button while an
  entry is open acts and closes the entry (FTXUI swallowed the mouse then); an Escape with nothing open is taken
  (RTXUI would end the loop).
- Traps (2026-11-07): a `--dump`/`--render until=` pattern must allow the DAC's steps - 5 V reads back `setUv=5000038`,
  0.25 A `setUa=249990`; a pattern for `setUa=250...` never matches and, with no time limit by design, hangs until
  ctest's TIMEOUT. `just tui` passed its arguments joined by spaces (`{{ args }}`): `until='^status out=1'` arrived
  as `until=^status` + `out=1` (an unknown command, exit 2), a `\r` lost its backslash - since 2026-11-07 the recipe
  is `[positional-arguments]` with `"$@"`. `v` / `i` keep the other setpoint from the last REPORTED Status (Model.hpp
  parseVolts/parseAmps; an Ack carries none): `v12` then `i0.5` before the next Status (1 s on the board) sends the
  old voltage back - a render's `until=` waits for the Status showing the first (`setUv=1(1999|2000)`), not the Ack.
  Not changed (FTXUI's screen did the same).
- **One `tui_e2e` timeout in three runs** (2026-11-07, machine at load ~13 under a full build, cause not found): ctest
  timed out (120 s); the verbose rerun hung at "the printer goes away and comes back" with Statuses still arriving
  after `stopFake` and no `link missing` - some fake still answered the socket (the timed-out run's, probably: a
  TIMEOUT kills e2e_test.sh, not the psu302_fake it started). The next clean run passed (24.6 s). Before a rerun
  after a timeout: `pgrep -af '[p]su302_'`, end what is left.
- **`psu302_fake` and g++ 16.2 `-Werror` in a Release tui tree** (CI's g++ tui job; found 2026-11-07 on a lone copy,
  there before the RTXUI port). **Fixed 2026-11-07** (dominic: reshape Controller.hpp, no suppression): the cause was
  Controller's two EMPTY `std::optional` readings (`celsius_`, `inputMv_`), whose never-written payload gcc 16 -O3
  took for "maybe uninitialized" once inlined into the fake's main - it named the wrong members (`cal_.vOutPpm`,
  `fanOverride_`), each optional alone still tripped it, and a plain `Controller` in the fake did not help. Now
  `heatsink_` (`DegC`) and `input_` (`MilliVolts`) are mp-units quantities in the wire's units with a no-reading value
  of their own (`Protocol::Status::unknown` °C; the lowest int32 mV, below every limit). Same behaviour:
  controller_test 9/9 (clang ASan/UBSan, g++ Debug and -O3). Images (one tree, HEAD's file swapped in): .text release
  -20 B, release_log -40 B, sanitize -84 B (`status()`'s `value_or` - flag load, literal, compare, `movne` - is one
  `ldrh`/`strh`; `run(SetEnabled)` likewise), debug (-Og) +96 B (the inlined quantity code -Og leaves); .vectors/.data
  differ only by the moved flash addresses; RAM the same (`sizeof(Controller)` 120 B either way: the 6 bytes go to
  padding before the 8-byte time points; main's frame 960 B); the other 60 images identical. tests/ and tui/ fetch
  mp-units v2.5.0 themselves (aglio's AGLIO_USE_MP_UNITS is local and unpushed).
- A unix socket path holds 107 bytes: the session scratchpad (`/tmp/claude-1000/-home-dominic-.../scratchpad/x.sock`) is
  longer, bind/connect fail - put a fake board's socket under `build_tui/`. e2e_test.sh falls back to mktemp.
- Protocol gaps for the tui (2026-10-06): `Get` answers a Status only - cal in use (and whether from flash) unreadable
  until a SetCalibration/StoreCalibration answers with it; Status says neither fan auto vs. fixed nor the link timeout;
  an Ack does not say which command it answers; no "board has reset" mark (a Status with output off is the only sign).
- `tui_e2e` waits for lines, not times (2026-10-13, plans/deterministic_tests): `psu302_tui --dump until=REGEX ...` ends
  at the line matching the last regex (in order, counted from the last command's send), no time limit anywhere -
  connect, first Status, lines; the script's `waitLine` watches a running dump. Before: fixed sleeps with 0.2 s margin
  vs the fake's first heatsink reading (1 s) and 1 s vs `Silence` (3 s). Bench too:
  `just tui --dump on until='^status out=1'` instead of guessing `seconds=`. Traps: a reply comes within the 150 ms
  pacing after the last send (count from the send, not after the pacing); without commands the first `link live` comes
  during the connect (count from the start).
