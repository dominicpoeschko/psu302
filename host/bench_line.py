#!/usr/bin/env python3
"""Line regulation and dropout of the psu302 with a DC input from the DP821A (plan D, bench supply).

    python3 -B host/bench_line.py [--vout 12] [--amps 0.3,0.5] [--vin-max 25] [--csv cal_runs/...]

Wiring: DP821A CH1 (60 V / 1 A) on X1 instead of the transformer (the LT4320 bridge takes DC either way round,
psu302/CLAUDE.md "X1"), already on (it powers the board); DMM6500 DC volts on the X2 sense pins (2/3: the regulated
voltage without the lead drop); DL3021A CC on X2 power pins. Per load current: the input steps down from --vin-max
(1 V steps, 0.1 V within 1.5 V of the output), at each point the DMM (NPLC 1, mean of 3), the DP821A's own V/A at
its terminals and the board's report. Line regulation = the slope of output against input over the points with
>= 3 V of headroom (uV/V); dropout = the smallest input - output where the output is still within 1 mV of its value
at --vin-max. The input goes back to --vin-max and the load off at the end; the DP821A channel stays on (the board
lives on it).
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
for sub in ("dmm", "load", "psu"):
    sys.path.insert(0, str(REPO.parent / "tools" / sub))
from dl3021 import Dl3021  # noqa: E402
from dmm6500 import Dmm6500  # noqa: E402
from dp821 import Dp821  # noqa: E402

TUI = REPO / "build_tui" / "psu302_tui"
STATUS = re.compile(r"^status out=(\d) cc=(\d) cv=(\d) uV=(-?\d+) uA=(-?\d+) .*inMv=(-?\d+) heatsink=(-?\d+) "
                    r".*faults=(0x[0-9a-f]+)")


def last_report(log: Path) -> re.Match | None:
    reps = [m for m in (STATUS.match(x)
                        for x in log.read_text().splitlines()) if m]
    return reps[-1] if reps else None


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--vout", type=float, default=12.0)
    ap.add_argument("--amps", default="0.3,0.5")
    ap.add_argument("--vin-max", type=float, default=25.0)
    ap.add_argument("--max-heatsink", type=int, default=65)
    ap.add_argument("--csv")
    a = ap.parse_args()
    if a.vin_max > 25:
        raise SystemExit(
            "the board's input has a 30 V clamp: --vin-max 25 at most")
    log = Path(a.csv).with_suffix(
        ".tui.log") if a.csv else Path("/tmp/bench_line.tui.log")
    rows = []
    with Dp821() as dp, Dmm6500(timeout=30) as dmm, Dl3021() as load:
        if not dp.is_on(1):
            raise SystemExit(
                "DP821A CH1 is off - it must power the board (X1) before this runs")
        dmm.configure("dcv", range_=100 if a.vout > 9 else 10)
        dmm.checked(":SENS:VOLT:DC:NPLC 1")
        dp.set(1, a.vin_max, 1.0)
        time.sleep(1.0)
        try:
            for amps in (float(x) for x in a.amps.split(",")):
                tui = subprocess.Popen([str(TUI), "--dump", f"set={a.vout:g},{amps + 0.3:.2f}", "on", "seconds=900"],
                                       stdout=open(log, "w"), stderr=subprocess.STDOUT)
                try:
                    time.sleep(2.0)
                    load.checked(":SOUR:TRAN 0")
                    load.set("cc", amps)
                    load.on()
                    vins = []
                    v = a.vin_max
                    while v > a.vout + 0.2:
                        vins.append(round(v, 2))
                        fine = a.vout + 1.5
                        # 1 V steps, then 0.1 V from fine
                        v = v - 0.1 if v <= fine + 1e-9 else max(v - 1.0, fine)
                    ref = None
                    print(f"--- {a.vout:g} V, load {amps:g} A", flush=True)
                    for vin in vins:
                        dp.set(1, vin, 1.0)
                        time.sleep(1.5)
                        out = statistics.fmean(dmm.read()[0] for _ in range(3))
                        dv, da, _ = dp.measure(1)
                        rep = last_report(log)
                        if ref is None:
                            ref = out
                        mode = "CC" if rep and rep[2] == "1" else "CV" if rep and rep[3] == "1" else "--"
                        rows.append((amps, vin, dv, da, out, int(
                            rep[6]) / 1e3 if rep else float("nan"), mode))
                        print(f"  in {dv:6.3f} V {1e3 * da:5.0f} mA (board {int(rep[6]) / 1e3 if rep else 0:6.2f})  "
                              f"out {out:.6f} V ({1e3 * (out - ref):+8.3f} mV)  {mode}  heatsink "
                              f"{rep[7] if rep else '?'}", flush=True)
                        if rep and (rep[1] != "1" or rep[8] != "0x00"):
                            print(
                                f"  board: out={rep[1]} faults={rep[8]} - stop", flush=True)
                            break
                        if rep and int(rep[7]) > a.max_heatsink:
                            print("  heatsink limit - stop", flush=True)
                            break
                        if out < ref - 0.05:
                            break
                    pts = [r for r in rows if r[0] == amps]
                    reg = [(r[2], r[4]) for r in pts if r[2] - r[4] >= 3.0]
                    if len(reg) >= 2:
                        mx, my = statistics.fmean(
                            x for x, _ in reg), statistics.fmean(y for _, y in reg)
                        slope = sum((x - mx) * (y - my) for x, y in reg) / \
                            sum((x - mx) ** 2 for x, _ in reg)
                        print(
                            f"  line regulation {1e6 * slope:+.1f} uV/V over {len(reg)} points", flush=True)
                    ok = [r for r in pts if abs(r[4] - ref) <= 1e-3]
                    if ok:
                        r = min(ok, key=lambda r: r[2])
                        print(f"  dropout: still within 1 mV at {r[2]:.3f} V in -> headroom {r[2] - r[4]:.3f} V "
                              f"(board's input reading {r[5]:.2f} V)", flush=True)
                finally:
                    load.off()
                    dp.set(1, a.vin_max, 1.0)
                    tui.terminate()
                    tui.wait(timeout=10)
        finally:
            dp.set(1, a.vin_max, 1.0)
            subprocess.run([str(TUI), "--dump", "off", "seconds=1"],
                           capture_output=True, timeout=30)
    if a.csv:
        with open(a.csv, "w") as f:
            f.write("load_A,vin_set,vin_V,vin_A,vout_dmm,vin_board,mode\n")
            f.writelines(",".join(str(x) for x in r) + "\n" for r in rows)
    return 0


if __name__ == "__main__":
    sys.exit(main())
