#!/usr/bin/env python3
"""Current calibration run of the psu302: DMM6500 in series (current, front 3 A terminals), DL3021A as the sink.
Measures and proposes, stores nothing.

    python3 host/cal_current.py [--points 0.1,0.2,...,1.0] [--max-heatsink 60] [--csv out.csv]

Wiring: X2+ -> DMM current input -> DMM LO -> load+, load- -> X2-.

Part 1, the reading (iReadPpm): the PSU in CV at --volts with its limit above every point, the load in CC at each
point. Board reading = c x I_true + d  ->  new iReadPpm = iReadPpm x c.
Part 2, the current limit (iOutPpm): the PSU's limit at each point, the load in CV at --load-volts below --volts, so
the PSU must regulate the current (the board has to report cc=1, or the run stops). I_true = a x I_set + b  ->  new
iOutPpm = iOutPpm / a.

Stops at any fault flag or a heatsink above --max-heatsink; the load input and the PSU output are switched off at
the end, on an error and on Ctrl-C.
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
sys.path.insert(0, str(REPO.parent / "tools" / "load"))
from dl3021 import Dl3021  # noqa: E402
from dmm6500 import Dmm6500  # noqa: E402

TUI = REPO / "build_tui" / "psu302_tui"
STATUS = re.compile(r"^status out=(\d) cc=(\d) cv=(\d) uV=(-?\d+) uA=(-?\d+) setUv=(-?\d+) setUa=(-?\d+) "
                    r"inMv=(-?\d+) heatsink=(-?\d+) .*faults=(0x[0-9a-f]+)")
DEFAULT_POINTS = "0.1,0.2,0.3,0.4,0.5,0.6,0.7,0.8,0.9,1.0"


def tui(*args: str, seconds: float) -> list[dict]:
    out = subprocess.run([str(TUI), "--dump", *args, f"seconds={seconds:g}"], capture_output=True, text=True,
                         timeout=seconds + 30)
    reports = []
    for line in out.stdout.splitlines():
        m = STATUS.match(line)
        if m:
            reports.append({"out": int(m[1]), "cc": int(m[2]), "cv": int(m[3]), "uV": int(m[4]), "uA": int(m[5]),
                            "setUv": int(m[6]), "setUa": int(m[7]), "inMv": int(m[8]), "heatsink": int(m[9]),
                            "faults": m[10]})
    if out.returncode != 0 or not reports:
        raise RuntimeError(
            f"psu302_tui --dump {' '.join(args)}: exit {out.returncode}\n{out.stdout}{out.stderr}")
    return reports


def fit(xs: list[float], ys: list[float]) -> tuple[float, float]:
    mx, my = statistics.fmean(xs), statistics.fmean(ys)
    a = sum((x - mx) * (y - my)
            for x, y in zip(xs, ys)) / sum((x - mx) ** 2 for x in xs)
    return a, my - a * mx


def window(seconds: float, dmm: Dmm6500) -> tuple[list[dict], list[float]]:
    """The board's status reports for `seconds`, and DMM readings taken during the same window."""
    proc = subprocess.Popen([str(TUI), "--dump", f"seconds={seconds:g}"], stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, text=True)
    readings = []
    while proc.poll() is None:
        readings.append(dmm.read()[0])
    out, err = proc.communicate()
    reports = []
    for line in out.splitlines():
        m = STATUS.match(line)
        if m:
            reports.append({"out": int(m[1]), "cc": int(m[2]), "uA": int(m[5]), "uV": int(m[4]),
                            "setUa": int(m[7]), "heatsink": int(m[9]), "faults": m[10]})
    if proc.returncode != 0 or not reports or not readings:
        raise RuntimeError(
            f"window: exit {proc.returncode}, {len(reports)} reports\n{out}{err}")
    return reports, readings


def guard(reports: list[dict], max_heatsink: int, where: str) -> None:
    for r in reports:
        if r["faults"] != "0x00" or r["out"] != 1:
            raise RuntimeError(f"{where}: board reports {r}")
        if r["heatsink"] > max_heatsink:
            raise RuntimeError(
                f"{where}: heatsink {r['heatsink']} degC above {max_heatsink}")


def main() -> int:
    ap = argparse.ArgumentParser(description=(__doc__ or "").split("\n\n")[0])
    ap.add_argument("--points", default=DEFAULT_POINTS,
                    help="amps, comma separated")
    ap.add_argument("--volts", type=float, default=5.0, help="PSU voltage")
    ap.add_argument("--load-volts", type=float, default=2.0,
                    help="load CV voltage in part 2")
    ap.add_argument("--settle", type=float, default=2.0)
    ap.add_argument("--max-heatsink", type=int, default=60)
    ap.add_argument("--iout-ppm", type=int, default=998_930,
                    help="the factor in use")
    ap.add_argument("--iread-ppm", type=int, default=998_950,
                    help="the factor in use")
    ap.add_argument("--csv", default=None,
                    help="prefix: <prefix>_read.csv and <prefix>_limit.csv")
    ap.add_argument("--only", choices=("read", "limit"),
                    default=None, help="run one part only")
    ap.add_argument("--read-seconds", type=float, default=3.2,
                    help="averaging window a point: board reports (one a second) and DMM readings side by side")
    a = ap.parse_args()
    points = [float(p) for p in a.points.split(",")]
    limit_above = max(points) * 1.2 + 0.05
    read_rows: list[dict] = []
    limit_rows: list[dict] = []

    try:
        with Dmm6500() as dmm, Dl3021() as load:
            dmm.configure("dci", nplc=1)

            if a.only != "limit":
                print(
                    f"part 1: the reading - PSU {a.volts} V CV (limit {limit_above:.2f} A), load CC", flush=True)
                load.set("cc", 0.0)
                tui(f"set={a.volts},{limit_above}", "on", seconds=0.5)
                time.sleep(0.5)
                guard(tui(seconds=1.2), a.max_heatsink, "start")
                load.on()
                for i_set in points:
                    load.set("cc", i_set)
                    time.sleep(a.settle)
                    reports, dmm_readings = window(a.read_seconds, dmm)
                    guard(reports, a.max_heatsink, f"read {i_set} A")
                    if any(r["cc"] for r in reports):
                        raise RuntimeError(
                            f"read {i_set} A: the PSU went into CC - limit too low? {reports[-1]}")
                    board = statistics.fmean(r["uA"] for r in reports) / 1e6
                    true_i = statistics.fmean(dmm_readings)
                    lv, li, _ = load.measure()
                    read_rows.append({"load_set_A": i_set, "board_A": board, "dmm_A": true_i, "load_A": li,
                                      "board_n": len(reports), "dmm_n": len(dmm_readings),
                                      "psu_V": reports[-1]["uV"] / 1e6, "load_V": lv, "heatsink": reports[-1]["heatsink"]})
                    print(f"  load {i_set:5.3f} A   DMM {true_i:9.6f}   board {board:9.6f}   board-DMM "
                          f"{1e3 * (board - true_i):+7.3f} mA   heatsink {reports[-1]['heatsink']} degC", flush=True)
                load.off()

            if a.only != "read":
                print(f"part 2: the limit - PSU {a.volts} V with the limit at each point, load CV {a.load_volts} V",
                      flush=True)
                load.set("cv", a.load_volts)
                for n, i_set in enumerate(points):
                    tui(f"set={a.volts},{i_set}", seconds=0.5)
                    if n == 0:
                        load.on()
                    time.sleep(a.settle)
                    reports = tui(seconds=3.2)
                    guard(reports, a.max_heatsink, f"limit {i_set} A")
                    if not all(r["cc"] for r in reports):
                        raise RuntimeError(
                            f"limit {i_set} A: the PSU is not in CC: {reports[-1]}")
                    set_a = reports[-1]["setUa"] / 1e6
                    true_i = statistics.fmean(dmm.read()[0] for _ in range(5))
                    board = statistics.fmean(r["uA"] for r in reports) / 1e6
                    limit_rows.append({"set_A": set_a, "dmm_A": true_i, "board_A": board,
                                       "psu_V": reports[-1]["uV"] / 1e6, "heatsink": reports[-1]["heatsink"]})
                    print(f"  limit {set_a:8.6f} A   DMM {true_i:9.6f}   out-set {1e3 * (true_i - set_a):+7.3f} mA   "
                          f"PSU {reports[-1]['uV'] / 1e6:6.3f} V   heatsink {reports[-1]['heatsink']} degC", flush=True)
                load.off()
    finally:
        try:
            tui("off", "set=0,0.01", seconds=0.5)
            print("PSU output off, 0 V / 10 mA")
        except Exception as e:  # noqa: BLE001
            print(
                f"!! could not switch the PSU output off: {e}", file=sys.stderr)

    if a.csv:
        for name, rows in (("read", read_rows), ("limit", limit_rows)):
            if rows:
                with open(f"{a.csv}_{name}.csv", "w", newline="") as f:
                    w = csv.DictWriter(f, fieldnames=list(rows[0]))
                    w.writeheader()
                    w.writerows(rows)
        print("wrote " + ", ".join(f"{a.csv}_{n}.csv" for n, rows in (("read", read_rows), ("limit", limit_rows))
                                   if rows))

    if len(read_rows) >= 2:
        ra, rb = fit([r["dmm_A"] for r in read_rows], [
                     r["board_A"] for r in read_rows])
        print(f"\nreading: board = {ra:.7f} x true {rb * 1e3:+.3f} mA  ->  iReadPpm {a.iread_ppm} -> "
              f"{round(a.iread_ppm * ra)}")
        for r in read_rows:
            print(
                f"    {r['dmm_A']:6.3f} A   reading after {1e3 * (r['board_A'] / ra - r['dmm_A']):+7.3f} mA")
    if len(limit_rows) >= 2:
        ga, gb = fit([r["set_A"] for r in limit_rows], [r["dmm_A"]
                     for r in limit_rows])
        print(
            f"limit:   true = {ga:.7f} x set {gb * 1e3:+.3f} mA  ->  iOutPpm {a.iout_ppm} -> {round(a.iout_ppm / ga)}")
        for r in limit_rows:
            print(
                f"    {r['set_A']:6.3f} A   limit after {1e3 * ((r['dmm_A'] - gb) / ga + gb - r['set_A']):+7.3f} mA")
    return 0


if __name__ == "__main__":
    sys.exit(main())
