# Output protection: relays, power loss, heat

## Relay switching spikes

- **Relay switching spikes, found and fixed 2026-10-07** (`host/bench_relays.py`, plan A3; DMM digitize 100 kS/s, analog
  edge trigger + pre-trigger; CR 10 ohm and CC 0.5 A at 5 V): sense relay K2 is a changeover whose common is feedback
  V_SENSE+ (only C64 4.7 nF + a 33 V clamp on it); in flight it floats, output ran up: **7.3-9.7 V at 5 V set, 0.4-0.9
  ms, in 5 of 12 switchings** (on: +8 ms, K2 to terminals; off: -11.5 ms, K2 inside first), plus +0.35 V / 40 us at
  every switch-on (regulator saturating on the setpoint step, ~17.5 V/ms). Fix: `RelaySequencer::setpointLive()` -
  voltage DAC 0 while a relay moves; switching off waits `SetpointSettle` 5 ms (DAC filter R21 4.7k x C84 100n = 0.47
  ms) before the first coil - and `app/SetpointRamp.hpp`: setpoint rises 1 V/ms, falls at once. After: 20/20 switchings
  at most +4 mV over level, rise 10-90 % 3.7-4.0 ms (5 V); host tests relay_test + setpoint_ramp_test. Side effect:
  output off reads ~0 V (DAC 0), not the setpoint. Traps: LoopUntilEvent stores the pre-trigger part as a RING - read
  `READ, REL`, sort by time, or the record jumps at the wrap; find the edge in the data, not at the nominal pre-trigger %.
- Relays on the scope 2026-10-07 (`host/bench_scope_relays.py`, CH1 1:1 on X2, full bandwidth, 25 MS/s = 40 ns, 5 V on
  6 ohm, 5 on/off cycles, `cal_runs/2026-10-07_scope_relays_*`): highest sample +160..+240 mV over level on every edge
  = 2-3 codes at 2 V/div (80 mV a code; 0 V shows -240 mV too) - no spike the DMM's 10 us missed. Rise 10-90 %
  3.95-3.97 ms (1 V/ms ramp), fall 0.51-0.53 ms (resistor discharging the output after DAC -> 0).

## Power-up, power fail and mains off (DP821A CH1 on X1, 2026-10-08)

- **Power-up with the output relay latched closed: X2 jumps to 13.5 V for ~12 ms** (`host/bench_brownout.py`, hard case:
  output on at 5 V, DP821A output off 3 s and on; scope Peak Detect, `cal_runs/2026-10-08_brownout_*`). K1/K2 are
  latching: a power loss leaves them, at power-up the regulator drives the output towards the input until firmware
  opens K1. Slow ramps (0.5 V / 0.1 s) down and up: X2 never above the set level (5.28 V = level + 1 scope code), 0.24
  V at most with output off. Every case ends in a POR boot, output off, faults 0x00.
- **Fixed 2026-10-08: power-fail check** (Controller::inputSample, every 6.25 ms conversion): 2 conversions in a row below
  13.5 V with output on -> output off, fault inputLow (0x10, latched until next SetEnabled), and
  RelaySequencer::urgentOff(): setpoint 0 for SetpointSettle, then K1 reset FIRST, then K2; switching on refused below
  14.0 V. Board: hard off/on and ramp with output on -> log
  `input below 13500 mV - output off, the output relay first`, POR at the return, X2 never above set level (13.5 V spike
  gone). Host tests controller_test + relay_test.
  Basis (DP821A on X1, `lowvin.py` in the session scratchpad): board dies between 11.6 and 11.4 V on X1 without
  switching; with on/off switching between 11.8/11.7 (works) and 11.6 V (dies), same with 5 ms and 20 ms coil pulses
  (pulse length costs nothing measurable); stays dead until the input rises (POR then). Relay pulses 20 ms since
  2026-10-08 (G6SK min. 10 ms, ADW1212HLW up to 15 ms; 5 ms before).
  Real power cuts at 0.85 A (DP821A CH1 off 3 s, 3x each): settle skipped -> X2 kicked to +10/-4 V for < 60 us when K1
  opened (K1 broke the load current); settle but only the VOLTAGE setpoint at 0 -> -3.2 / -4.2 V at +9.2 ms (= K1
  opening): regulator kept feeding the CC load 0.85 A at 0.16 V through its unchanged current limit. Since 2026-10-08
  main.cpp gates the current setpoint with setpointLive() too -> 3/3 clean (-0.64..+5.28 V = scope codes); normal
  on/off at CC 0.5 A on the scope -0.4..+0.24 V. `bench_brownout.py --cases manual --window 30` records while someone
  switches the real supply.
- **Real mains-off at 1 A (dominic, 2026-10-08)**: transformer on X1, 5 V, DL3021A CC 1.0 A (board 0.993 A), mains off ~5
  s and on, 4 times (`--cases manual`, scope armed on output falling): each time `input below 13500 mV - output off`,
  output falls ~100 ms after the switch, 5 V -> 0 in ~2 ms, nothing above level (0.5 ms means max 5.10-5.22 V before,
  <= 0.41 V after), POR at the return with output off, no spike (`cal_runs/2026-10-08_mains_1A_*`). Peak Detect shows
  +-4 V bursts < 2 ms as the mains switch opens and closes: its spark coupled into the scope leads, not the output
  (judge such records with a 0.5 ms mean). J-Link left the core halted after one of the PORs again (trap above; reset).

## Over temperature

- Heat, fan not on heatsink, 2026-10-07 (`host/bench_thermal.py`, 3 V, CC 1 A, ~13.4 W in the pass stage,
  `cal_runs/2026-10-07_thermal_nofan.csv`): 32 -> 80 degC in 11.7 min, nearly linear ~4 degC/min, no plateau below 80
  without airflow. At 80 degC `over temperature - output off ...`, faults 0x01, red LED, current to 0; below 70 degC in
  3.6 min -> cleared at 69 degC (`faults 0x01 -> 0x00`), output stays off by design. Fan curve per FanCurve.hpp:
  260/340/500 permille at 32/33/35 degC, 1000 from 40 degC (1113 -> 2120 rpm, free air). 0 UB.
