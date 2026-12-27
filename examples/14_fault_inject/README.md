# 14_fault_inject

Faults on purpose with `Kvasir::Fault::Inject` (Kvasir_SDK `kvasir/Runtime/FaultInject.hpp`) at the chip's
`Port::UnmappedAddress` (0xF000 0000, chip_stm32f413 `src/chip/StartUp.hpp`), the fault records they leave, and the
default fatal end that brings the board back by itself. A tour across two resets: boot 1 sets off a load, boot 2
checks its record and sets off a store, boot 3 checks that one and runs on healthy. It judges itself:
`FAULTINJ|DONE|ok=..|fail=..`.

## What it shows

- **`Kvasir::Fault::Inject::busFaultLoad()`**: one word load from `Port::UnmappedAddress` - an address no bus slave
  answers at, never a cast in the example. 0xE010 0000-0xFFFF FFFF is Device memory, execute-never, in the Cortex-M4's
  default map (PM0214 2.2.3 Table 13) and reserved on this chip (RM0430 Rev 8 2.2.2 Table 1; that an access there is
  a bus error the RM does not say in words - this example is where it shows). A load waits for its data, so the error
  is precise: CFSR.PRECISERR + BFARVALID and BFAR = 0xF000 0000 (PM0214 4.4.12).
- **`Kvasir::Fault::Inject::busFaultStore()`**: one word store there. A write to Device memory may be buffered
  (PM0214 2.2.1) and the write buffer is used for the default memory map (ACTLR.DISDEFWBUF = 0, PM0214 4.4.1), so the
  error arrives after the store retired: CFSR.IMPRECISERR, no fault address (4.4.12). The `dsb`
  after the store waits for it to complete.
- **The default fault handler and its end**: `Fault::HandlerFor<>` records the CRC-checked full fault record
  (`Kvasir::Fault::lastFault`), then its default `Fault::FaultReaction`, `OnFault::Panic`, raises a panic of cause
  `fault` (a second record, `Kvasir::Panic::lastPanic`), and the panic's default end reboots through the chip's
  `Port::Reboot` (`AnnouncedReset::announce()` + SYSRESETREQ): the next boot says `reset cause: software`. No step
  needs a person or a power cycle.
- **`Kvasir::Boot::ReportInMain` + `Boot::takePrevious()`**: main takes both records once, prints them with
  `Boot::logBoot(cause, previous)` - the same lines `Boot::Report<>` prints ("the run before this one ended in a
  fault ...", the record's registers, the panic) - and checks them against the step that set them off.

## Wiring

None.

## Expected log

Written from the code, **not run on the board yet** (added 2026-10-21, step 133; run owed,
`plans/refactor_analysis/sam_board_runs.md` row 133). `just flash fault_inject_sanitize` starts the tour (any boot
that is not the tour's own reboot starts it afresh):

```
boot: <version> reset cause: pin
14_fault_inject: reset cause pin: the tour starts (2 steps, unmapped address 0xf0000000)
FAULTINJ|STEP|0|busFaultLoad: a load from 0xF0000000
boot: <version> reset cause: software
the run before this one ended in a fault on core 0 (1 since the last report, this is the first): CFSR 0x00008200 HFSR 0x00000000 ... BFAR 0xf0000000 ...
...                                         (the frame and the rest: Fault::logFault's four lines, the last:)
  type(busFault) forced(false) info(preciseDataAccessError) address(optional(0xf0000000))
the run before this one ended in a panic: fault, PC=0x080..., detail 5 (...)     (detail = IPSR, 5 = BusFault)
FAULTINJ|CHECK|busFaultLoad: a load from 0xF0000000|ok|cfsr=0x00008200|hfsr=0x00000000|bfar=0xf0000000|pc=0x080....
FAULTINJ|STEP|1|busFaultStore: a store to 0xF0000000
boot: <version> reset cause: software
the run before this one ended in a fault on core 0 (1 since the last report, this is the first): CFSR 0x00000400 HFSR 0x00000000 ...
...
  type(busFault) forced(false) info(impreciseDataAccessError) address(none)
the run before this one ended in a panic: fault, PC=0x080..., detail 5 (...)
FAULTINJ|CHECK|busFaultStore: a store to 0xF0000000|ok|cfsr=0x00000400|hfsr=0x00000000|bfar=...|pc=0x080....
FAULTINJ|DONE|ok=2|fail=0
```

CFSR 0x8200 = BFARVALID (bit 15) + PRECISERR (bit 9), 0x400 = IMPRECISERR (bit 10); HFSR stays 0 because the
fault handler enables the BusFault exception (SHCSR) - a HardFault (HFSR.FORCED) would mean it did not. If no
bus error comes, the step says `did not fault|FAIL` and the board runs on. Wait with `kvasir_bench.py wait-for build
fault_inject_sanitize 'FAULTINJ\|DONE' --timeout 30`, then `kvasir_bench.py crash` (decodes the same records while
they are there) and `kvasir_bench.py ub` (0 reports).
