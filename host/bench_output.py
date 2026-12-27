#!/usr/bin/env python3
"""Output tests of the psu302 with the DMM6500 in series (current, front 3 A jack) and the DL3021A as the load:
load regulation, the CV -> CC changeover, a short circuit. Stores nothing on the board.

    python3 host/bench_output.py [--max-heatsink 55] [--only regulation|crossover|short]

Wiring as for cal_current.py: X2+ -> DMM current input -> DMM LO -> load+, load- -> X2-. The voltage is the board's
own (calibrated) reading at its sense point; the current is the DMM's.
Every test ends with the load input and the PSU output off (also on an error or Ctrl-C), and stops at a fault or a
heatsink above --max-heatsink.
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
STATUS = re.compile(r"^status out=(\d) cc=(\d) cv=(\d) uV=(-?\d+) uA=(-?\d+) setUv=(-?\d+) setUa=(-?\d+) "
                    r"inMv=(-?\d+) heatsink=(-?\d+) .*faults=(0x[0-9a-f]+)")


def tui(*args: str, seconds: float) -> list[dict]:
    out = subprocess.run([str(TUI), "--dump", *args, f"seconds={seconds:g}"], capture_output=True, text=True,
                         timeout=seconds + 30)
    reports = [{"out": int(m[1]), "cc": int(m[2]), "cv": int(m[3]), "V": int(m[4]) / 1e6, "A": int(m[5]) / 1e6,
                "inV": int(m[8]) / 1e3, "heatsink": int(m[9]), "faults": m[10]}
               for m in (STATUS.match(line) for line in out.stdout.splitlines()) if m]
    if out.returncode != 0 or not reports:
        raise RuntimeError(
            f"psu302_tui --dump {' '.join(args)}: exit {out.returncode}\n{out.stdout}{out.stderr}")
    return reports


class Bench:
    def __init__(self, dmm: Dmm6500, load: Dl3021, max_heatsink: int) -> None:
        self.dmm, self.load, self.max_heatsink = dmm, load, max_heatsink

    def point(self, label: str, settle: float = 2.0, seconds: float = 3.2) -> dict:
        time.sleep(settle)
        reports = tui(seconds=seconds)
        for r in reports:
            if r["faults"] != "0x00" or r["out"] != 1:
                raise RuntimeError(f"{label}: board reports {r}")
            if r["heatsink"] > self.max_heatsink:
                raise RuntimeError(
                    f"{label}: heatsink {r['heatsink']} degC above {self.max_heatsink}")
        i = statistics.fmean(self.dmm.read()[0] for _ in range(5))
        last = reports[-1]
        res = {"V": statistics.fmean(r["V"] for r in reports), "I_dmm": i, "I_board": last["A"], "cc": last["cc"],
               "cv": last["cv"], "inV": last["inV"], "heatsink": last["heatsink"]}
        mode = "CC" if res["cc"] else "CV" if res["cv"] else "--"
        print(f"  {label:18} {res['V']:9.5f} V  {1e3 * i:9.3f} mA (DMM)  {mode}  in {res['inV']:6.2f} V  "
              f"heatsink {res['heatsink']} degC", flush=True)
        return res


def regulation(b: Bench) -> None:
    print("A. load regulation: 5 V, limit 1.2 A, load CC 0..1 A")
    tui("set=5,1.2", "on", seconds=0.5)
    b.load.set("cc", 0.0)
    b.load.on()
    rows = []
    for i in (0.0, 0.25, 0.5, 0.75, 1.0):
        b.load.set("cc", i)
        rows.append(b.point(f"load CC {i:.2f} A"))
    b.load.off()
    dv = rows[-1]["V"] - rows[0]["V"]
    di = rows[-1]["I_dmm"] - rows[0]["I_dmm"]
    print(f"  -> {1e3 * dv:+.3f} mV for {di:.3f} A: {1e3 * dv / di:+.3f} mV/A "
          f"({1e6 * dv / rows[0]['V']:+.0f} ppm of 5 V over the step)")


def crossover(b: Bench) -> None:
    print("B. CV -> CC changeover: 5 V, limit 0.5 A, load CR 20 .. 6 ohm (CC expected below 10 ohm)")
    tui("set=5,0.5", "on", seconds=0.5)
    b.load.set("cr", 20.0)
    # 20 ohm is above the low range (up to 15 ohm)
    b.load.checked(":SOUR:RES:RANG 16000")
    b.load.on()
    low = False
    for r in (20.0, 15.0, 12.0, 11.0, 10.5, 10.2, 9.8, 9.5, 9.0, 8.0, 6.0):
        # the level first: the range switch refuses a level outside the new range
        b.load.set("cr", r)
        if r <= 15.0 and not low:
            b.load.checked(":SOUR:RES:RANG 15")
            low = True
        res = b.point(f"load CR {r:5.1f} ohm")
        # judged by the measured current: the DMM's shunt and the leads add ~0.5 ohm to the nominal resistance
        if res["cc"] and abs(res["I_dmm"] - 0.5) > 0.002:
            print(
                f"     !! CC, but {1e3 * res['I_dmm']:.3f} mA instead of the 500 mA limit")
        if res["cv"] and res["I_dmm"] > 0.5 + 0.002:
            print(
                f"     !! CV, but {1e3 * res['I_dmm']:.3f} mA above the 500 mA limit")
    b.load.off()


def short(b: Bench) -> None:
    print("C. short circuit: 5 V, limit 0.5 A, load CR at its minimum (low range) for 5 s, then released")
    tui("set=5,0.5", "on", seconds=0.5)
    b.point("before (no load)")
    # inside both ranges, so the switch to the low one is accepted
    b.load.set("cr", 10.0)
    b.load.checked(":SOUR:RES:RANG 15")
    b.load.checked(":SOUR:RES:LEV:IMM MIN")
    rmin = float(b.load.query(":SOUR:RES:LEV:IMM?"))
    b.load.on()
    b.point(f"short ({rmin:.3f} ohm)", settle=1.0, seconds=5.2)
    b.load.off()
    b.point("released", settle=1.0)


def dropout(b: Bench) -> None:
    print("D. dropout: load CC 0.5 A and 1 A, the setpoint raised from 10 V until the output stops following")
    for amps in (0.5, 1.0):
        b.load.set("cc", 0.0)
        tui(f"set=10,{amps + 0.2:.2f}", "on", seconds=0.5)
        b.load.set("cc", amps)
        b.load.on()
        last_ok = None
        v = 10.0
        while v <= 30.0:
            tui(f"set={v:g},{amps + 0.2:.2f}", seconds=0.3)
            res = b.point(f"{amps:.1f} A, set {v:4.1f} V",
                          settle=1.5, seconds=2.2)
            short_by = v - res["V"]
            if short_by > 0.010 or res["cc"]:
                print(f"  -> at {amps:.1f} A: follows up to {last_ok} V; at {v:g} V the output is {res['V']:.3f} V "
                      f"({1e3 * short_by:.0f} mV short), input {res['inV']:.2f} V: headroom needed "
                      f"{res['inV'] - res['V']:.2f} V")
                break
            last_ok = v
            v += 0.5
        b.load.off()
        tui("set=5,0.01", seconds=0.3)


def main() -> int:
    ap = argparse.ArgumentParser(description=(__doc__ or "").split("\n\n")[0])
    ap.add_argument("--max-heatsink", type=int, default=55)
    ap.add_argument("--only", choices=("regulation",
                    "crossover", "short", "dropout"))
    a = ap.parse_args()
    tests = {"regulation": regulation, "crossover": crossover,
             "short": short, "dropout": dropout}
    try:
        with Dmm6500() as dmm, Dl3021() as load:
            dmm.configure("dci", nplc=1)
            b = Bench(dmm, load, a.max_heatsink)
            for name, fn in tests.items():
                if a.only in (None, name):
                    fn(b)
                    load.off()
    finally:
        try:
            tui("off", "set=0,0.01", seconds=0.5)
            print("PSU output off, 0 V / 10 mA")
        except Exception as e:  # noqa: BLE001
            print(
                f"!! could not switch the PSU output off: {e}", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
