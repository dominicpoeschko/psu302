# 13_health_watchdog

The STM32F413's independent watchdog gated by the health supervisor: `Kvasir::Watchdog<Config>` with
`gatedFeed = true` (chip_stm32f413 `src/chip/Watchdog.hpp`) with `Kvasir::Health::Supervisor` (Kvasir_SDK `kvasir/Health/Health.hpp`).
Two checks - `blink` from a main-loop `turn()` (every 100 ms, allowed 300 ms) and `tick` from TIM13's update
interrupt (`Kvasir::Timer::Tick` at 100 Hz, allowed 50 ms) - and a supervisor serviced every main-loop turn that
feeds the watchdog only while both check in. A tour across boots like test_examples `98_health_watchdog`: each boot
silences one check, the next boot names it from the starvation record; the last step hangs the main loop, which the
watchdog catches with no record. It judges itself: `HEALTH|DONE|ok=..|fail=..`.

## What it shows

- **The gated IWDG**: with `gatedFeed = true` the plain `arm()` and `feed()` do not compile; `arm(FeedKey)` and
  `feed(FeedKey)` take the key only the supervisor holds (`Health/HealthKey.hpp`), and the supervisor's first
  `service()` arms it. Its `Timeout` - what the supervisor checks its period against (`Health::WatchdogShape`) - is
  the shortest timeout, with the LSI at its fastest (47 kHz); the reset comes 500 to ~1450 ms after the last feed
  (the LSI is 16.1 to 47 kHz, DS11581 Table 46). The STM32 IWDG cannot be stopped (RM0430 Rev 8 22.3), so there is
  no `Health::holdOff()` for it: after a reset it runs again only once software starts it (22.3.1: unless the
  hardware-watchdog option is set - this board's option bytes have WDG_SW = 1, psu302/CLAUDE.md), so nothing bites
  while the boot waits for the printer. A debugger halt freezes it (DBG_IWDG_STOP).
- **`Kvasir::Health::Check<C>`** in an entry's `Extends` and `Health::checkIn<C>()` where the progress is - one store,
  from the TIM13 interrupt too.
- **The default `StopFeeding` policy**: the starved check named in an error line and in a CRC-checked `.noInit`
  record, the coming reset announced to the printer, then the IWDG bites: the next boot says `reset cause: iwdg` and
  `Supervisor::takeLastStarvation()` reads the record (check, silence, window).
- **A hung loop**: no supervisor turn, no record - the watchdog alone ends the run.
- The statistics: each check's longest silence, `Supervisor::worstMs(i)`.
- Every error recovers by itself: each step ends in a reset after which the board runs healthy again; after the last
  step it stays supervised, the watchdog fed.

## Wiring

None.

## Expected log

Written from the code, **not run on the board yet** (added 2026-10-21, step 133; run owed,
`plans/refactor_analysis/sam_board_runs.md` row 133). `just flash health_watchdog_sanitize` starts the tour (the
flash reset reads as `pin`, any cause but `iwdg` starts it afresh):

```
boot: <version> reset cause: pin
13_health_watchdog: IWDG PR <pr> RLR <rlr>, fires <shortest> to <longest> us after the last feed; the tour starts
HEALTH|CHECK|healthy second: both checks within their windows|ok
HEALTH|STEP|silencing blink
health: check 'blink' silent 310 ms (allowed 300 ms): watchdog reset follows
boot: <version> reset cause: iwdg
HEALTH|RECORD|check #0 'blink'|silent 310 ms|allowed 300 ms
HEALTH|CHECK|silenced blink: named, silent just over 300 ms|ok
HEALTH|CHECK|healthy second: both checks within their windows|ok
HEALTH|STEP|silencing tick
health: check 'tick' silent 60 ms (allowed 50 ms): watchdog reset follows
boot: <version> reset cause: iwdg
HEALTH|RECORD|check #1 'tick'|silent 60 ms|allowed 50 ms
HEALTH|CHECK|silenced tick (an interrupt's check): named, silent just over 50 ms|ok
HEALTH|CHECK|healthy second: both checks within their windows|ok
HEALTH|STEP|hanging the main loop
boot: <version> reset cause: iwdg
HEALTH|CHECK|main loop hung: the watchdog bit, no starvation record (nobody judged)|ok
HEALTH|CHECK|healthy second: both checks within their windows|ok
HEALTH|DONE|ok=7|fail=0
```

The silences are a supervisor period (10 ms) past the window or less. Wait for the end with `kvasir_bench.py
wait-for build health_watchdog_sanitize 'HEALTH\|DONE' --timeout 30`, then `kvasir_bench.py ub` (0 reports).
