# 06_i2c_temp

## What it shows

`Kvasir::I2c::Master`: the heatsink sensor IC29 (TC74A1-3.3 on the schematic) on I2C3 (PA8 SCL, PC9
SDA, AF4) at 50 kHz. Both 0x48 and 0x49 are tried once - a TC74**A1** answers at 0x49, the board's
first firmware read 0x48 - then the one that answered is read once a second.

And `Master::writeRegister(address, reg, bytes)` (START, address+W, the register, the bytes, STOP - the SMBus
"write byte", TC74 data sheet DS21462D Figure 3-1) with `readRegister` back, on the TC74's CONFIG register
(command RWCR 0x01, Table 4-1), once after the sensor first answered:

- CONFIG <- 0x80 (D7 SHDN, standby: the converter halts, TEMP is frozen, the port keeps working - 3.1.1); read
  back: SHDN 1 and D6 DATA_RDY 0, which SHDN resets (Table 4-2 Note 1).
- CONFIG <- 0x00 (normal); read back: SHDN 0.
- DATA_RDY is polled every 10 ms until it is set again (a conversion after SHDN clears, Figure 4-1), bounded by
  500 ms - twice the 250 ms the data sheet gives as the longest conversion after a power-on (1.0 Note 2; the rate is
  a nominal 8 samples/s).

One `TC74|CHECK` line per step, then `TC74|DONE|ok=..|fail=..`. If the way back to normal mode fails, CONFIG <- 0x00
is written again before every later read until it is taken (no sensor left in standby).

## Expected log

Written from the code, **not run on the board yet** (the CONFIG tour added 2026-10-21, step 133; run owed,
`plans/refactor_analysis/sam_board_runs.md` row 133); the lines before it ran on 2026-10-06:

```
06_i2c_temp: I2C3 CCR 500 TRISE 51
TC74 at 0x48: ok
TC74 at 0x49: nack
TC74 CONFIG <- 0x80: ok
TC74 CONFIG in standby: 0x80
TC74|CHECK|standby: SHDN reads 1, DATA_RDY reset by it|ok
TC74 CONFIG <- 0x00: ok
TC74 CONFIG back in normal mode: 0x00
TC74|CHECK|normal: SHDN reads 0|ok
TC74|CHECK|DATA_RDY set after the first conversion, within 500 ms|ok
TC74 DATA_RDY after <n>ms                    (about one conversion, ~125 ms at 8 samples/s)
TC74|DONE|ok=3|fail=0
ok: 26 degC, bus resets 0
```

The board answers at 0x48 (2026-10-06; psu302/CLAUDE.md). Without an answer both addresses are
tried again once a second (and the tour runs once one answers). A first line `TC74 at 0x48: busy` after ~40 ms is
the BUSY flag the pin setup latches (chip_stm32f413 `I2c::Master::preEnableRuntimeInit` clears it).
