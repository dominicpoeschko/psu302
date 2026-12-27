#!/usr/bin/env python3
"""Voltage calibration run of the psu302 against the DMM6500 on X2 - measures and proposes, stores nothing.

    python3 host/cal_voltage.py [--points 0.5,1,2,...] [--limit-a 0.01] [--settle 2] [--csv out.csv]

Needs: the psu302 firmware running with a printer (the TUI's default socket), build_tui/psu302_tui built
(`just tui --dump`), the DMM6500 on X2 (kvasir_work/tools/dmm). Nothing else on X2: the current limit is 10 mA.

Per point: set V (limit --limit-a), output on, wait --settle s, then average the board's own reading over 3 status
reports and 5 DMM readings at NPLC 10. At the end the output is switched off and the setpoint returned to 0 V.

The calibration factors (app/Scaling.hpp) are gains only:
- setpoint: DAC code = V_set x vOutPpm / LSB. True output = a x V_set + b  ->  new vOutPpm = vOutPpm / a.
- reading:  reading = counts x LSB / vReadPpm. Board reading = c x V_true + d  ->  new vReadPpm = vReadPpm x c.
The offsets b and d stay (the firmware has no offset term); the residuals after the new gains are printed.
"""
from __future__ import annotations

import argparse
import csv
import re
import statistics
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent
sys.path.insert(0, str(REPO.parent / "tools" / "dmm"))
from dmm6500 import Dmm6500  # noqa: E402

TUI = REPO / "build_tui" / "psu302_tui"
STATUS = re.compile(
    r"^status out=(\d) .*? uV=(-?\d+) uA=(-?\d+) setUv=(-?\d+) setUa=(-?\d+).*faults=(0x[0-9a-f]+)")
DEFAULT_POINTS = "0.5,1,2,3,4,5,6,7,8,9,10,11,12,13,14"


def tui(*args: str, seconds: float) -> list[tuple[int, int, int, int, str]]:
    """Run the TUI's dump mode; the status reports it printed: (out, uV, setUv, uA, faults)."""
    out = subprocess.run([str(TUI), "--dump", *args, f"seconds={seconds:g}"], capture_output=True, text=True,
                         timeout=seconds + 30)
    reports = []
    for line in out.stdout.splitlines():
        m = STATUS.match(line)
        if m:
            reports.append((int(m[1]), int(m[2]), int(m[4]), int(m[3]), m[6]))
    if out.returncode != 0 or not reports:
        raise RuntimeError(
            f"psu302_tui --dump {' '.join(args)}: exit {out.returncode}\n{out.stdout}{out.stderr}")
    return reports


def fit(xs: list[float], ys: list[float]) -> tuple[float, float]:
    """Least squares y = a x + b."""
    mx, my = statistics.fmean(xs), statistics.fmean(ys)
    sxx = sum((x - mx) ** 2 for x in xs)
    a = sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / sxx
    return a, my - a * mx


def main() -> int:
    ap = argparse.ArgumentParser(description=(__doc__ or "").split("\n\n")[0])
    ap.add_argument("--points", default=DEFAULT_POINTS,
                    help="volts, comma separated")
    ap.add_argument("--limit-a", type=float, default=0.01)
    ap.add_argument("--settle", type=float, default=2.0)
    ap.add_argument("--vout-ppm", type=int, default=999_330,
                    help="the factor in use (default: the firmware's)")
    ap.add_argument("--vread-ppm", type=int, default=999_290,
                    help="the factor in use (default: the firmware's)")
    ap.add_argument("--csv", default=None)
    a = ap.parse_args()
    points = [float(p) for p in a.points.split(",")]
    rows = []
    try:
        with Dmm6500() as dmm:
            dmm.configure("dcv", nplc=10)
            for i, v in enumerate(points):
                tui(f"set={v},{a.limit_a}", *
                    (["on"] if i == 0 else []), seconds=0.5)
                time.sleep(a.settle)
                reports = tui(seconds=3.2)
                if any(r[0] != 1 or r[4] != "0x00" for r in reports):
                    raise RuntimeError(f"at {v} V the board reports {reports}")
                board = statistics.fmean(r[1] for r in reports) / 1e6
                set_v = reports[-1][2] / 1e6
                dmm_v = [dmm.read()[0] for _ in range(5)]
                true_v = statistics.fmean(dmm_v)
                rows.append({"set_V": set_v, "board_V": board, "dmm_V": true_v,
                             "dmm_spread_uV": (max(dmm_v) - min(dmm_v)) * 1e6, "board_uA": reports[-1][3]})
                print(f"{set_v:9.6f} V set   board {board:10.6f}   DMM {true_v:10.6f}   "
                      f"out-set {1e3 * (true_v - set_v):+8.3f} mV   board-DMM {1e3 * (board - true_v):+8.3f} mV",
                      flush=True)
    finally:
        try:
            tui("off", "set=0,0.01", seconds=0.5)
            print("output off, 0 V")
        except Exception as e:  # noqa: BLE001
            print(f"!! could not switch the output off: {e}", file=sys.stderr)

    if a.csv:
        with open(a.csv, "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=list(rows[0]))
            w.writeheader()
            w.writerows(rows)
        print(f"wrote {a.csv}")

    sets = [r["set_V"] for r in rows]
    trues = [r["dmm_V"] for r in rows]
    boards = [r["board_V"] for r in rows]
    ga, gb = fit(sets, trues)       # true = ga x set + gb
    ra, rb = fit(trues, boards)     # board = ra x true + rb
    new_out = round(a.vout_ppm / ga)
    new_read = round(a.vread_ppm * ra)
    print(
        f"\nsetpoint: true = {ga:.7f} x set {gb * 1e3:+.3f} mV   ->  vOutPpm  {a.vout_ppm} -> {new_out}")
    print(
        f"reading:  board = {ra:.7f} x true {rb * 1e3:+.3f} mV   ->  vReadPpm {a.vread_ppm} -> {new_read}")
    print("\nexpected after the new gains (offsets stay):")
    for r in rows:
        # the DAC part scales by 1/ga with the new vOutPpm
        out_err = (r["dmm_V"] - gb) / ga + gb - r["set_V"]
        rd_err = (r["board_V"] / ra - r["dmm_V"])
        print(
            f"  {r['set_V']:7.3f} V   output {1e3 * out_err:+7.3f} mV   reading {1e3 * rd_err:+7.3f} mV")
    return 0


if __name__ == "__main__":
    sys.exit(main())
