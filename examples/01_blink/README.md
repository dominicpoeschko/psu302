# 01_blink

## What it shows

The chip package on its own: the linker script (vectors at 0x0800 0000), the vector table, the clock
tree from the 8 MHz crystal to 100 MHz (`Kvasir::Rcc::ClockTree`), SysTick, two GPIO outputs, the
RTT log and `Kvasir::PM::resetCause()`. LED_GREEN (PC13) toggles every 500 ms (a toggle is an ODR read + one BSRR write, RM0430 7.3.5: chip_stm32f413 `chip/OdrToggle.hpp`).

And the clock's recovery (`Kvasir::Rcc::Recovery<Tree, Clock>`, chip_stm32f413 `chip/ClockRecovery.hpp`,
listed as `HW::ClockRecovery` in every psu302 main): `ClockTree::init()` runs in coreClockInit, before
the memory init, writes registers only (every wait bounded with `OnTimeout::Report`, whatever wait
policy the image injects) and gives up on a crystal that does not start - the board then runs on the
16 MHz HSI. That is no latch: the recovery, a `Hook::MainLoop` entry, retries on a doubling pause
(100 ms up to 10 s of `Clock`) - it restarts the HSE while HSERDY is clear and switches to the PLL
(`ClockTree::switchToPll()`, init()'s second half) once it is set. At tick 4 the example puts the chip
into the state init() leaves after a crystal that did not start (SYSCLK on the HSI, the PLL off, the
prescalers and FLASH_ACR at reset, HSEON set): the crystal runs here, so the first due turn switches back.

And the chip contract's identity and probe queries, one line at boot: `Kvasir::Chip::part` (an enum,
`Part::stm32f413rg`) and `Kvasir::Chip::partName` (chip_stm32f413 `src/chip/Variant.hpp`, both from the package's
`KVASIR_CHIP_STM32F413RG` define - the silicon's own answer is DBGMCU_IDCODE.DEV_ID 0x463, RM0430 34.6.1), and
`Kvasir::Chip::debuggerPresent()` (`src/chip/DebuggerPresent.hpp`): constexpr true on this chip, which keeps no
"a probe was seen" bit (the SAM chips answer from DSU DBGPRES); uc_log's `Kvasir::Chip::DebuggerPresent` functor is
the same query.

## Expected log

Written from the code, **not run on the board yet** (the part line added 2026-10-21, step 133; run owed,
`plans/refactor_analysis/sam_board_runs.md` rows 132 and 133):

```
boot: <version> reset cause: pin            (por after a power-up, software after a J-Link reset)
01_blink on 302 PSU channel module (STM32F413RG): clock init ok, SYSCLK 100000000 Hz, PLL M 4 N 100 P 2 Q 5
01_blink: part STM32F413RG (stm32f413rg), debugger present true
tick 0
tick 1
tick 2
tick 3
clock: back on the 16 MHz HSI as after a crystal that did not start: hseDidNotStart
clock: recovered, init ok, SYSCLK 100000000 Hz (1 recoveries)
tick 4
tick 5
...
```

The recovery line comes about 0.6 s after the warning (the first pause, 100 ms of a SysTick clock
that runs 6.25x slow on the HSI). `clock init hseDidNotStart` on the first line means the crystal did not
start within the bounded wait at boot: the board runs on the HSI (every time in the log 6.25x too long)
until the same recovery switches over - a "clock: recovered" line without the warning before it.
