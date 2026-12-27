# Calibration and DC accuracy

## Calibration runs (2026-10-06)

- Default cal 2026-10-06, nothing on X2, 10 mA limit: set 0.1/2.5/5/10/12/14 V -> board reading within -19..+222 uV, CV,
  no faults, vin sags 70 mV at 14 V - self-consistency only (DAC, ADC share the cal).
  `build_tui/psu302_tui --dump set=V,A on seconds=N` / `off`. DMM6500 on X2 (polarity checked: +1 V reads +1.0005 V): set 1 V -> 1.000460 V (board
  0.999943), 5 V -> 5.002218 V (board 5.000125): output ~+0.04 % above board reading. Output off -> DMM -0.43 mV: relay
  opens (board still read the setpoint: sense relay follows the output relay, measured before it; since the relay fix
  of 2026-10-07 DAC is 0 while off, ~0 V).
- Voltage 2026-10-06 (`host/cal_voltage.py`, DMM6500 NPLC 10 on X2, no load, 10 mA limit, 0.5-14 V in 15 points, CSVs in
  `cal_runs/`): vOutPpm 999330 -> **998911**, vReadPpm 999290 -> **998888** (pure gain: +0.042 % output, -0.040 %
  reading). Verified over the link: output - set +0.06..+0.25 mV, reading - DMM -0.08..-0.16 mV (before up to +5.9 /
  -5.8 mV); refit moves them 2-3 ppm. 9 V at +0.24 mV both runs (DAC code nonlinearity?). **Stored to flash** (dominic;
  `psu302_tui --dump store`, output off, ~160 ms sector erase): boot
  `calibration from flash: 998911 998930 998888 998950 1005731 ppm`; 10 V after reset = 10.000140 V on the DMM.
- Current 2026-10-06 (`host/cal_current.py`: DMM6500 in series on the front 3 A jack, DL3021A sink, 0.1-1 A; reading:
  PSU CV 5 V + load CC; limit: PSU limit + load CV 2 V, board must say cc=1): iOutPpm 998930 -> **998555** (+0.038 %),
  iReadPpm 998950 -> **998620** (-0.033 %). Verified in RAM: limit - set +0.01..+0.04 mA (refit 0 ppm); reading - DMM
  -0.20..+0.11 mA (refit -110 ppm = within scatter: 3 one-second reports a point). Long averaging
  (`--only read --read-seconds 15`: ~15 reports a point, DMM same window): iReadPpm 998620 -> **998535**, verified
  -0.008..-0.029 mA over 0.1-1 A (refit 15 ppm). Heatsink 39 -> 48 degC: shunt tempco may sit in the gain - a cold run
  would differ slightly. **Full set stored** (dominic): `calibration from flash: 998911 998555 998888 998535 1005731 ppm`.
- Input voltage 2026-10-06 (`host/cal_vin.py`, DMM DC volts across the unregulated input, leads swapped -> `--invert`;
  load on X2): firmware took 16 back-to-back conversions (~0.3 ms) once a second - always the same ripple phase (1 s =
  50 mains periods): board/DMM 1.0060 at 0 A (ripple 8 mV rms), 1.0013 at 1 A (66 mV rms). Fixed in `src/main.cpp`: one
  conversion every 6.25 ms, mean of 16 = 100 ms = 5 periods at 50 Hz, 6 at 60 Hz; three loads now agree within +-21 mV
  (~1 ADC count, 18 mV at the input). vInPpm (was the PC tool's) 1005731 -> **1000880**, stored (dominic's standing OK
  for calibrations): full set `998911 998555 998888 998535 1000880 ppm`. PC tool's 1.053 factor (Scaling.hpp comment)
  compensated nothing this board has.

## Drift with temperature

- **A2 drift 2026-10-07** (`cal_voltage.py --points 1,5,12`, no load; cold = heatsink 34 degC, hot = 60 degC right after
  the soak, `cal_runs/2026-10-07_a2_{cold,hot}.csv`): output - set -0.5..-0.9 ppm/K, reading - DMM +0.5..+1.0 ppm/K (12
  V: +0.305 -> +0.047 mV and -0.349 -> -0.062 mV), per K of HEATSINK (board warms less). Room temperature 2026-10-08
  (heatsink 23-24 degC, 20 V DC from the DP821A, `cal_runs/2026-10-08_a2_roomtemp.csv`): output - set
  +0.069/+0.206/+0.581 mV at 1/5/12 V, reading - DMM -0.065/-0.243/-0.597 mV; at 12 V +0.581 (24) -> +0.305 (34) ->
  +0.047 mV (60 degC heatsink) = -1.2 ppm/K over the span, steeper near room temperature (board lags heatsink).

## Load regulation, CV -> CC and dropout (DL3021A load, DMM6500)

- Output tests 2026-10-06 (`host/bench_output.py`, DMM in series, calibrated; fan NOT on heatsink, kept < 55 degC): load
  regulation 5 V, 0 -> 1 A: -16 uV at the sense point (-3 ppm); input 18.1 -> 16.6 V. CV -> CC: limit 0.5 A, CR 20 -> 6
  ohm: CV until demand passes 0.5 A, then CC at 500.011..500.030 mA. "Short" (CR 0.08 ohm, low range): CC 500.1 mA, no
  fault, back to 5 V CV on release - but PSU stood at 2.96 V: through the DMM no dead short (~5.9 ohm loop).
- Dropout 2026-10-06 (`bench_output.py --only dropout`, transformer): follows the setpoint to 16.0 V at 0.5 A (16.5 ->
  16.372 V, input 17.24 V), 15.0 V at 1 A (16 -> 15.580 V, input 16.70 V): ~0.9 / ~1.1 V above the board's input
  reading, an average - the ripple valley limits. In dropout neither CV nor CC reported.
- Current reading vs the DL3021A: board 6.8 mA BELOW the load's reading at 0.1/0.3/0.5 A, ~0 with no load, with or
  without scope (2026-10-07, same setting: board 512-513 mA). Load read ~7 mA high vs the DMM on 2026-10-06 - board
  probably right; open until a DMM-in-series check.

## Line regulation and dropout on DC input (DP821A CH1 on X1, 2026-10-08)

- Line regulation at 12 V (`host/bench_line.py`, DMM on sense pins): +6.6 / +14.7 uV/V at 0.5 / 0.3 A, output within
  +-0.2 mV for 25 -> 14 V in. Dropout: within 1 mV down to 13.10 V in at 0.3 A, 13.30 V at 0.5 A (headroom 1.10 / 1.30
  V at X1, 0.77 / 0.79 V vs the board's input reading - leads, F1 and bridge drop the rest).

## The one-hour soak

- **A5 one-hour soak 2026-10-07** (`host/bench_soak.py`, 10 V, DL3021A CC 0.5 A, DMM NPLC 10 every 10 s on the X2 sense
  pins, `cal_runs/2026-10-07_a5_soak.*`): 6753 board reports, faults 0x00 throughout, 0 UB, no reset; heatsink 30 -> 61
  degC (levels at 60-61, fan 1000 permille / 2100 rpm, free air). Output 10.00020 -> 10.00010 V while warming (stdev 41
  uV, 398 clean readings, spread 0.21 mV). Events: DMM leads swapped at 3.4 min (dominic); at 23:17:51 local CC at the
  0.8 A limit at 0.427 V for ~3 s (something shorted X2 to ~0.53 ohm), back to CV by itself, no fault - unplanned short
  test passed.

## Instruments and their traps

- Trap 2026-10-07 (false alarm): `psu302_tui --dump ... seconds=N` keeps printing after the load switched off - take
  reports from while the load was on (by time); a 'last report' check said 0 A and CV while the board had read 512 mA.
- DL3021A's own current reads ~7 mA high at 50 mA (bottom of its 4 A range, 2026-10-06): DMM is the reference. Load
  input and PSU output both off: load still shows 4-5 V (floating node; DMM as voltmeter -0.4 mV).
- Trap: `dmm6500.py read res` leaves the DMM in ohms, `Dmm6500.read()` reads in whatever function is set - then sources
  its test current into X2 and prints ohms as 'V'. Read `dcv` once before a sweep.

## The scope's ground loop

- **Ground loop 2026-10-07** (scope CH1 1:1 earth-referenced + DMM + ~7 ohm resistor on X2): output OFF board current
  -27..-33 mA (-20..-50 uA with only the floating DMM); under load DMM below board voltage by ~0.27 ohm x I (0.5/1/1.5 V
  set at 38/109/191 mA board: -10.5/-26/-51.5 mV) - current bypasses/crosses the shunt. Resistor (rated 6 ohm 4 A)
  reads 6.410 ohm 2-wire through X2 (relay open): true 76/152/226 mA, board 35-43 mA LOW. Scope AND resistor off (DMM
  only, X2 open): -16..-33 uA, board vs DMM +0.01..+0.16 mV at 0.5/1/1.5 V - board fine, no reflash. Resistor back,
  scope off: output off -26 uA, board I = DMM V / 6.36 ohm within ~0.3 mA (76.7/154.0/231.1 mA) - **confirmed: the
  scope's earth on X2- was the -30..-40 mA error** (loop earth -> scope shield -> X2- -> current shunt -> board GND ->
  J-Link USB -> PC earth); break it (USB isolator on the J-Link, or a differential probe) before the scope goes on X2.
  Left: DMM below board by ~0.14 ohm x I (11.5/23.6/30.3 mV) = poor connection X2 to resistor where the DMM sits
  (dominic). Fix chosen: SWD isolator (CLAUDE.md); checked same day, scope (1:1) + DMM + resistor on X2: output off
  -24..-34 uA, board I 77.9/156.0/234.7 mA = DMM V / 6.36-6.39 ohm, scope mean within 9 mV of DMM at 500 mV/div - loop
  broken.
