# 10_boot_guard

`Kvasir::BootGuard` on the STM32F413, through the chip's `Kvasir::PM::resetKind()`, and the latched
`Kvasir::PM::resetCause()`. A tour across one reset: a fresh start, then an IWDG hang the guard must count. It judges
itself: `RESETKIND|DONE|ok=..|fail=..`.

## What it shows

- **`Kvasir::BootGuard::Guard<Config, Clock>` in the Startup list** right after the log backend (`limit = 2`, the
  default reaction `OnLimit::Log`). It reads `PM::resetKind()` in its `runtimeInit`, before `main()`.
- **`PM::resetKind()`** = `toResetKind(resetCause())` (`chip_stm32f413/src/chip/ResetCause.hpp`, host-tested in
  `chip_stm32f413/tests/reset_cause_test.cpp`): `iwdg`/`wwdg` -> `watchdogTimeout`, `software` -> `softwareRequest`,
  `pin` -> `external`, `por` -> `powerOn`, `bor` -> `brownOut`, `lowPower` -> `lowPower`.
- **`PM::resetCause()` latched once per run**: the first call (the guard's) reads RCC_CSR's flags and clears them
  with RMVF (RM0430 Rev 8 6.3.24); `main()`'s boot report reads the same cause again. Before the latch the second
  read saw cleared flags and said `unknown`. Each boot checks it: the cause is the same on every call, the kind is its
  mapping, and the flags in RCC_CSR are all 0 afterwards (`latched, flags cleared`).
- The hang: the guard counts a watchdog timeout without a panic or fault record as a failed run
  (`watchdog, no record`).

## Wiring

None.

## Expected log

`boot_guard_sanitize`, after `just flash boot_guard_sanitize` (the flash reset reads as `pin` on this bench; a probe
that resets by SYSRESETREQ gives `software`). The first boot's guard line depends on what the board ran before.

```
boot: <version> reset cause: pin
boot guard: ...
10_boot_guard: the tour starts (limit 2)
RESETKIND|CHECK|latched, flags cleared|cause=pin|kind=external|verdict=...|ok
10_boot_guard: not feeding the 500 ms watchdog - expect a reset
boot: <version> reset cause: iwdg
boot guard: failure, 1 failed run(s) in a row (last: watchdog, no record), limit 2 (boot 1, 1 failure(s) in all)
RESETKIND|CHECK|latched, flags cleared|cause=iwdg|kind=watchdogTimeout|verdict=failure|last=watchdog, no record|consecutive=1|ok
RESETKIND|CHECK|watchdog hang counted|cause=iwdg|kind=watchdogTimeout|verdict=failure|last=watchdog, no record|consecutive=1|ok
RESETKIND|DONE|ok=3|fail=0
```

Not run on the board yet (built 2026-10-18; the run is owed with the SAM board runs,
`plans/refactor_analysis/sam_board_runs.md`).
