#!/usr/bin/env python3
"""Input-voltage calibration of the psu302 (vInPpm): DMM6500 (DC volts) across the unregulated DC input, the DL3021A
on X2 to load it. Measures and proposes, stores nothing.

    python3 host/cal_vin.py [--loads 0,0.5,1.0] [--invert]

--invert: the DMM leads are swapped (it reads the input negative). The firmware's reading is a gain only
(app/Scaling.hpp inputMillivolts: counts x 3.3 V / 4096 x 104.7k / 4.7k x vInPpm): board = c x true -> new vInPpm =
vInPpm / c. The ripple (DMM AC volts) is printed per point: the board's ADC average and the DMM's NPLC-10 average
both see the mean, which is what is compared.
"""
from __future__ import annotations

import argparse
import re
import statistics
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent
sys.path.insert(0, str(REPO.parent / "tools" / "dmm"))
sys.path.insert(0, str(REPO.parent / "tools" / "load"))
from dl3021 import Dl3021  # noqa: E402
from dmm6500 import Dmm6500  # noqa: E402

TUI = REPO / "build_tui" / "psu302_tui"
STATUS = re.compile(
    r"^status out=(\d) .* inMv=(-?\d+) heatsink=(-?\d+) .*faults=(0x[0-9a-f]+)")


def reports(*args: str, seconds: float) -> list[tuple[int, int, int, str]]:
    out = subprocess.run([str(TUI), "--dump", *args, f"seconds={seconds:g}"], capture_output=True, text=True,
                         timeout=seconds + 30)
    rs = [(int(m[1]), int(m[2]), int(m[3]), m[4])
          for m in (STATUS.match(l) for l in out.stdout.splitlines()) if m]
    if out.returncode != 0 or not rs:
        raise RuntimeError(
            f"psu302_tui --dump {' '.join(args)}: exit {out.returncode}\n{out.stdout}{out.stderr}")
    return rs


def main() -> int:
    ap = argparse.ArgumentParser(description=(__doc__ or "").split("\n\n")[0])
    ap.add_argument("--loads", default="0,0.5,1.0",
                    help="load currents in A (0 = output off)")
    ap.add_argument("--invert", action="store_true",
                    help="the DMM leads are swapped")
    ap.add_argument("--vin-ppm", type=int, default=1_005_731,
                    help="the factor in use")
    ap.add_argument("--max-heatsink", type=int, default=55)
    a = ap.parse_args()
    sign = -1.0 if a.invert else 1.0
    rows = []
    try:
        with Dmm6500() as dmm, Dl3021() as load:
            for amps in (float(x) for x in a.loads.split(",")):
                if amps > 0:
                    load.set("cc", 0.0)
                    reports("set=5,1.2", "on", seconds=0.5)
                    load.set("cc", amps)
                    load.on()
                time.sleep(2.0)
                dmm.configure("dcv", nplc=10)
                rs = reports(seconds=5.2)
                if any(r[3] != "0x00" or r[2] > a.max_heatsink for r in rs):
                    raise RuntimeError(f"at {amps} A: {rs}")
                true_v = sign * \
                    statistics.fmean(dmm.read()[0] for _ in range(5))
                board = statistics.fmean(r[1] for r in rs) / 1e3
                dmm.configure("acv")
                ripple = dmm.read()[0]
                rows.append((amps, true_v, board, ripple))
                print(f"  load {amps:3.1f} A   DMM {true_v:8.4f} V   board {board:8.4f} V   "
                      f"board/DMM {board / true_v:.5f}   ripple {1e3 * ripple:6.1f} mV rms", flush=True)
                load.off()
    finally:
        try:
            reports("off", "set=0,0.01", seconds=0.5)
            print("PSU output off, 0 V / 10 mA")
        except Exception as e:  # noqa: BLE001
            print(
                f"!! could not switch the PSU output off: {e}", file=sys.stderr)
    c = sum(r[2] for r in rows) / sum(r[1] for r in rows)
    print(
        f"\nboard = {c:.5f} x true  ->  vInPpm {a.vin_ppm} -> {round(a.vin_ppm / c)}")
    for amps, true_v, board, _ in rows:
        print(f"    {amps:3.1f} A   after {1e3 * (board / c - true_v):+7.1f} mV")
    return 0


if __name__ == "__main__":
    sys.exit(main())
