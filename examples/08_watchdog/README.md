# 08_watchdog

## What it shows

`Kvasir::Chip::reboot()` (chip/Reboot.hpp, the same name on every chip): a boot that is not the reboot's own
reboots through it - announced to the log printer first, then AIRCR SYSRESETREQ - and the next boot reads
`software` (RCC_CSR.SFTRSTF). That boot runs `Kvasir::Watchdog` (the IWDG): 500 ms (at the fastest LSI; its `Timeout`, the
shortest, is what Health::Supervisor checks against), fed every 100 ms for 5 s, then no more. The board resets and
the next boot says why, then reboots again: the two alternate. A halt in the debugger does not trigger it
(DBGMCU_APB1_FZ.DBG_IWDG_STOP).

## Expected log

```
boot: <version> reset cause: pin
08_watchdog: rebooting through Kvasir::Chip::reboot() - expect reset cause software
boot: <version> reset cause: software
08_watchdog: PR 1 RLR 2937, fires after 500085 to 1459875 us
not feeding any more - expect a reset
boot: <version> reset cause: iwdg
08_watchdog: rebooting through Kvasir::Chip::reboot() - expect reset cause software
boot: <version> reset cause: software
...
```

Built, not run since the reboot step was added (no psu302 board handed over; plans/refactor_analysis
sam_board_runs.md).
