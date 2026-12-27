#!/usr/bin/env python3
"""Heat test of the psu302: heats the pass stage with the DL3021A on X2 and watches the firmware's protection.

    python3 host/bench_thermal.py [--volts 3] [--amps 1.0] [--abort-at 85] [--max-minutes 45] [--csv FILE]

The PSU at --volts with the load sinking --amps: the pass stage dissipates about (input - output) x current. Expected:
at 80 degC (App::Controller::OverTemperature) the firmware switches the output off and reports overTemperature
(0x01); the load current falls to 0; below 70 degC the fault clears, the output stays off until a host asks.
Stops by itself: --abort-at (the firmware did not switch off), no rise for 5 minutes below 80 (a plateau),
--max-minutes, the cool-down done. Ends with the load input and the PSU output off (also on an error or Ctrl-C).
The status is read in back-to-back TUI dumps, so the link stays alive (5 s link-loss timeout).
"""
from __future__ import annotations

import argparse
import csv
import re
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent
sys.path.insert(0, str(REPO.parent / "tools" / "load"))
from dl3021 import Dl3021  # noqa: E402

TUI = REPO / "build_tui" / "psu302_tui"
STATUS = re.compile(r"^status out=(\d) cc=(\d) cv=(\d) uV=(-?\d+) uA=(-?\d+) .* inMv=(-?\d+) heatsink=(-?\d+) "
                    r"fanPermille=(\d+) fanRpm=(\d+) faults=(0x[0-9a-f]+)")


def status(*args: str, seconds: float) -> list[dict]:
    out = subprocess.run([str(TUI), "--dump", *args, f"seconds={seconds:g}"], capture_output=True, text=True,
                         timeout=seconds + 30)
    rs = [{"out": int(m[1]), "cc": int(m[2]), "V": int(m[4]) / 1e6, "A": int(m[5]) / 1e6, "inV": int(m[6]) / 1e3,
           "heatsink": int(m[7]), "fan": int(m[8]), "rpm": int(m[9]), "faults": int(m[10], 16)}
          for m in (STATUS.match(l) for l in out.stdout.splitlines()) if m]
    if out.returncode != 0 or not rs:
        raise RuntimeError(
            f"psu302_tui --dump {' '.join(args)}: exit {out.returncode}\n{out.stdout}{out.stderr}")
    return rs


def main() -> int:
    ap = argparse.ArgumentParser(description=(__doc__ or "").split("\n\n")[0])
    ap.add_argument("--volts", type=float, default=3.0)
    ap.add_argument("--amps", type=float, default=1.0)
    ap.add_argument("--abort-at", type=int, default=85)
    ap.add_argument("--max-minutes", type=float, default=45)
    ap.add_argument("--plateau-minutes", type=float, default=5)
    ap.add_argument("--csv", default=None)
    a = ap.parse_args()
    rows: list[dict] = []
    t0 = time.monotonic()
    tripped_at = None
    cleared_at = None
    try:
        with Dl3021() as load:
            load.set("cc", 0.0)
            status(f"set={a.volts:g},{a.amps + 0.2:.2f}", "on", seconds=1.2)
            load.set("cc", a.amps)
            load.on()
            peak, peak_at = -100, 0.0
            while True:
                for r in status(seconds=5.2):
                    t = time.monotonic() - t0
                    _, li, _ = load.measure()
                    r.update(t=round(t, 1), load_A=li)
                    rows.append(r)
                    if r["heatsink"] > peak:
                        peak, peak_at = r["heatsink"], t
                if r["heatsink"] >= a.abort_at:
                    print(
                        f"!! {r['heatsink']} degC >= {a.abort_at}: the firmware did not switch off - aborting")
                    break
                over = r["faults"] & 0x01
                if over and tripped_at is None:
                    tripped_at = r["t"]
                    print(f"  >>> over temperature at {r['heatsink']} degC after {r['t'] / 60:.1f} min: output "
                          f"{'off' if r['out'] == 0 else 'STILL ON'}, load {1e3 * li:.0f} mA, faults {r['faults']:#04x}")
                    load.off()  # nothing more to sink; watch the cool-down
                if tripped_at is not None and not over and cleared_at is None:
                    cleared_at = r["t"]
                    print(f"  >>> fault cleared at {r['heatsink']} degC after {(r['t'] - tripped_at) / 60:.1f} min of "
                          f"cooling: output {'off (as it should)' if r['out'] == 0 else 'ON (should stay off)'}")
                    break
                print(f"  {r['t'] / 60:5.1f} min  heatsink {r['heatsink']:3d} degC  fan {r['fan']:4d} permille "
                      f"{r['rpm']:5d} rpm  out {r['out']}  {1e3 * r['A']:6.1f} mA  in {r['inV']:5.2f} V  "
                      f"P_pass ~{(r['inV'] - r['V']) * r['A']:4.1f} W  faults {r['faults']:#04x}", flush=True)
                if tripped_at is None and r["t"] - peak_at > 60 * a.plateau_minutes:
                    print(
                        f"  plateau: {peak} degC, no rise for {a.plateau_minutes:g} min - stopping")
                    break
                if r["t"] > 60 * a.max_minutes:
                    print(f"  {a.max_minutes:g} minutes - stopping")
                    break
            load.off()
    finally:
        try:
            status("off", "set=0,0.01", seconds=0.5)
            print("PSU output off, 0 V / 10 mA")
        except Exception as e:  # noqa: BLE001
            print(
                f"!! could not switch the PSU output off: {e}", file=sys.stderr)
        if a.csv and rows:
            with open(a.csv, "w", newline="") as f:
                w = csv.DictWriter(f, fieldnames=list(rows[0]))
                w.writeheader()
                w.writerows(rows)
            print(f"wrote {a.csv}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
