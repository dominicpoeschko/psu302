# Output noise, ripple and transients

## Noise (DMM6500, MDO3014)

- Noise via DMM 2026-10-06 (`host/bench_noise.py`, DMM on X2, load connected): AC volts (30 Hz detector) 0.57-0.60 mV rms
  at 5 V/0.5-1 A, ~1.2-1.3 mV unloaded, jumping (spread 0.55 mV) - **meaningless: DMM floor (leads shorted,
  `bench_noise.py --floor`) on AC volts 6.1 mV rms (spread 2.1 mV)**. Digitize 1 MS/s, 50 mV out, unloaded: 213 uV rms
  / 1.7 mV p-p, BUT dominated by setup: 50/150/250 Hz 38/40/12 uV (transformer field into lead loop), 248 kHz line 87
  uV, broadband > 200 kHz; board's share tiny: 100 Hz ripple 1.3 uV, DAC dither 2.9 uV at 12.5 kHz. Digitize floor 51
  uV rms / 468 uV p-p, 50/150 Hz 16/17 uV (lead loop), 248 kHz 2.3 uV, 20-200 kHz 36 uV, > 200 kHz 31 uV: the 248 kHz
  line and ~200 uV rms HF are the setup's (load or PSU), not the meter's. "Output off" is no floor: X2 floats.
  2026-10-07, load disconnected, twisted leads, 50 mV: 122 uV rms / 1.4 mV p-p (floor 51 / 468) = ~110 uV rms above
  floor, mostly > 20 kHz; 248 kHz 1.1 uV (= it was the DL3021A); ripple 1.8 uV, dither 2.2 uV; 50/150 Hz 25/29 uV (lead
  pickup); 32.2 kHz line (15-17 uV) is the DMM's own (in the shorted-lead record too). Fold at the 50 kHz dither tick
  (period searched +-400 ppm, 1 us bins): nothing above random - DAC updates do not spike the output (a "20 us spacing"
  between > 4 sigma events was an event-grouping artifact: fold before believing a spacing). Supply vs. pickup in the
  ~110 uV not separable with this meter: next a scope with an LNA, 20 Hz-20 MHz. Heatsink 28 -> 39 degC, no fault.
- **Scope noise D1, 2026-10-07** (`host/bench_scope_noise.py`, MDO3014 CH1 1:1 via BNC-banana, twisted leads on X2, 6
  ohm load, SWD isolator; AC, 1 MOhm, 20 MHz limit, Hi-Res; `cal_runs/2026-10-07_scope_noise_r6*`). No DMM, 0.5/1/2/5 V
  at 61-795 mA, rms uV: 20 Hz-20 kHz 46/51/52/57, 20-200 kHz 110/111/107/106 (broadband, falling with frequency, no
  line above 11 uV, same at every load), 0.2-2 MHz 154-188 (= lead floor 158). Lines: 12.5 kHz dither 23-24 uV (from 1
  V up), 50/100/150 Hz <= 3 uV, 344.5 kHz ~13-23 uV. Lead floor (plugs shorted at X2-): 32/44/158 uV - PSU adds ~35-45
  uV in 20 Hz-20 kHz, ~100 uV in 20-200 kHz (the DMM's ~110 uV). **2-20 MHz not measurable this way**: the unshielded
  banana loop picks up 1.5-3 mV rms (lines 20.8-21.7 MHz, radio), 40-80 mV p-p - every p-p number at 20 MHz bandwidth
  here is pickup. Setup effects: DMM on X2 adds 2.5-3 mV of ~4 MHz; output OFF with resistor + DMM on X2: 1-1.5 MHz
  ringing bursts (+-60 mV, every 2-21 us), gone with output on (regulator holds X2), not the isolator (same with its
  supply off). A 10x probe on the PCB: its floor (1.4 mV rms, 19 mV p-p) hides everything.

## Ripple: transformer vs DC input

- **Ripple towards dropout 2026-10-07** (`host/bench_scope_ripple.py`, DL3021A CC 0.5/0.8 A, 10-16 V, CH1 AC Hi-Res):
  100 Hz 83-101 uV rms, 200 Hz 29-49, 300 Hz 7-20, flat from 10 V to the last regulating point (16.0 V at 0.5 A, 15.5 V
  at 0.8 A); 16 V at 0.8 A falls out (15.77 V, 54 mV rms 100 Hz) - abrupt. The ~90 uV is the load's wiring/earth, not
  the regulator: 6 ohm resistor at the same 5 V / 0.8 A gave 3 uV at 100 Hz.
- Ripple on DC (`bench_scope_ripple.py`, CC 0.5 A): 100 Hz still 55-78 uV - so 2026-10-07's ~90 uV is the load sinking
  current, not the rectifier; <1 kHz 115-143 uV (270 on the transformer). Noise, no load (`bench_scope_noise.py`, DMM
  off, `cal_runs/2026-10-08_scope_noise_dc*`): 20 Hz-20 kHz 41/58/72 uV, 20-200 kHz 54/94/104 uV at 0.5/5/12 V -
  broadband grows with the output: the regulator's own, not the transformer's; 100 Hz 2-5 uV with the load's input off.

## Load transients and hand steps

- Load transient via DMM 2026-10-07 (`host/bench_transient.py`, plan A1): not measurable. DL3021A sinking ~0.5 A puts a
  line at exactly 10.00 kHz, ~1.35 mV (+5 kHz ~270 uV) on the output, same in CC and CR, at 0.9 V and 5 V
  (`cal_runs/2026-10-07_osc_*.csv`); absent without load current (1 V range control 223 uV rms). Fixed round frequency
  independent of operating point = the load's own digital loop, not the PSU's (that would shift) - to prove: a passive
  power resistor instead. Steps (~20 uV at 0.4 A from the 100 Hz lines) drown in it. Traps: reading 100 000 samples
  back takes > 5 s - a background `psu302_tui --dump` keeps the link alive; 1 us fold bins with a period search leave
  empty bins (read as 0 V, fake 0.9 V edges): 2 us bins, skip periods with empty bins; check the record's spectrum for
  the expected step lines before trusting a fold.
- **Load transient on the scope 2026-10-07** (`host/bench_scope_transient.py`, plan A1): DL3021A CONT 0.1 <-> 0.5 A, 2.03
  ms period, slew MAX (0.300 A/us), rear Imon OUT on CH4, CH1 1:1 on X2, 5 V; one 200 ms Hi-Res record, 98 edges each
  way found in Imon, averaged (`cal_runs/2026-10-07_scope_transient_*`). **Load current ramps over ~320 us (10-90 %),
  ~1.3 A/ms, whatever the slew setting** (CH1 follows Imon's shape: the current, not a slow monitor). CH1: static step
  -7.9 / +7.9 mV = 19.1-19.2 mOhm x I (sense point to banana plugs - the connection; board's own load regulation -16
  uV/A), no dynamic deviation above residual noise (+-0.4 mV rms 0.25-0.31 mV, max 0.9 mV): a 0.4 A step at 1.3 A/ms is
  held within < 1 mV; a fast (us) step needs the resistor + MOSFET.
- Hand step 2026-10-07 (`host/bench_scope_handstep.py`, 6 ohm plugged onto / pulled off X2 by hand at 5 V, one 25 s
  Hi-Res record at 2.5 us, 4 cycles): a trigger on the step fires on lead pickup - record long, find the edges. Plug-in:
  1.9-2.7 ms contact bounce, +-100 mV spikes (clipped), then steady; pull-off: one 18-26 mV excursion, back within 0.8
  ms. Static +-13 mV change (16 mOhm x 0.8 A) has the 'wrong' sign: scope ground sits in the resistor's current path at
  X2 - the board regulates at its sense point.

## CV -> CC and back: the integrator windup

- **CV -> CC and back, scope 2026-10-07** (`host/bench_scope_cc.py`, 5 V, limit 0.5 A, load on at CC 1.5 A, 3 runs,
  `cal_runs/2026-10-07_scope_cc_*`): load pulls 1.47 A from the output capacitance while output falls 5 -> 0 V in ~200
  us (~45 uF); limit overshoots to 0.66 A (+32 %) at ~200 us, within 5 % by ~1 ms, ends 0.48-0.50 A. **Back to CV (load
  off): output climbs 10.6 V/ms (0.5 A into ~45 uF), overshoots to 5.36-5.40 V (+0.4 V, 8 %) for ~50 us** before
  settling - CV loop wound up while CC held it.
  Cause (schematic, 2026-10-08): integrator windup of CV error amp IC15 (LTC2057, +-10 V; integrator R19 2.2k / C87 4.7
  nF, -IN = V_SENSE_FIL, +IN = V_SET_FIL). Its output V_ERROR reaches control node VI_ERROR via R23 2.2k || C89 100 nF;
  CC amp IC16 (I_ERROR) pulls VI_ERROR down via D7 SD103; VI_ERROR -> R24 2.2k -> T8 2N7002 -> TIP147 pass stage. While
  CC holds the node IC15 winds towards +10 V; when CC lets go the node gets it (C89 passes the step directly). Firmware
  cannot fix it: V setpoint reaches IC15 through the 0.47 ms DAC filter (R21/C84), output measured ~6 x a second, any
  setpoint above the output still winds IC15 up. Plan (dominic, 2026-10-08): 1. scope V_ERROR, VI_ERROR, I_ERROR
  through a CC -> CV transition (`bench_scope_cc.py`); 2. then a tracking anti-windup clamp on IC15 (Schottky + ~10-47k
  from V_ERROR to IC15 -IN, referenced to VI_ERROR - values from the measurement) as a rework, before/after with the
  same script.
