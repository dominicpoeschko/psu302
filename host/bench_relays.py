#!/usr/bin/env python3
"""The output switching on and off under load (plan A3): what the two latching relays do to X2.

    python3 host/bench_relays.py [--volts 5] [--loads cr:10,cc:0.5] [--csv-prefix cal_runs/relays]

Setup A: DMM voltage jacks and the DL3021A both on X2. The firmware (app/RelaySequencer.hpp): on = output relay K1
(5 ms coil pulse), 5 ms recovery, then the sense relay K2 to the terminals; off = K2 to the inside first, then K1.
The DMM digitizes at 100 kS/s on the 10 V range, armed on an analog edge at half the output voltage (rising for on,
falling for off) with 25 % pre-trigger (DMM6500 manual 9-19, :TRIGger:LOAD "LoopUntilEvent", ATRigger), so the
capture is aligned to the edge whatever the PC's timing. Reported: rise/fall time 10-90 %, over/undershoot, and every
excursion of more than --event-mv from the settled level (a sense-relay gap shows as one).
Only one client can hold the board's duplex channel: one TUI process sends `on` and keeps the link alive while the
samples are fetched; `off` comes from the next one, sent after the DMM is armed.
"""
from __future__ import annotations

import argparse
import subprocess
import sys
import time
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
REPO = HERE.parent
sys.path.insert(0, str(REPO.parent / "tools" / "dmm"))
sys.path.insert(0, str(REPO.parent / "tools" / "load"))
from dl3021 import Dl3021  # noqa: E402
from dmm6500 import Dmm6500  # noqa: E402

TUI = REPO / "build_tui" / "psu302_tui"
RATE = 100_000
POINTS = 100_000
PRE = 25  # percent before the trigger


def tui(*args: str, seconds: float) -> subprocess.Popen:
    return subprocess.Popen([str(TUI), "--dump", *args, f"seconds={seconds:g}"], stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True)


def arm(dmm: Dmm6500, level: float, slope: str) -> None:
    dmm.checked(f":SENS:DIG:VOLT:ATR:EDGE:LEV {level:g}")
    dmm.checked(f":SENS:DIG:VOLT:ATR:EDGE:SLOP {slope}")
    dmm.checked(':TRAC:CLE "defbuffer1"')
    dmm.checked(
        f':TRIG:LOAD "LoopUntilEvent", ATR, {PRE}, ENT, 0, "defbuffer1"')
    dmm.write(":INIT")


def fetch(dmm: Dmm6500, timeout: float = 10.0) -> np.ndarray:
    t_end = time.monotonic() + timeout
    while True:
        if dmm.query(":TRIG:STAT?").split(";")[0].strip().upper() in ("IDLE", "ABORTED", "FAILED"):
            break
        if time.monotonic() > t_end:
            dmm.write(":ABOR")
            raise RuntimeError(
                "the DMM never triggered: no edge through the trigger level")
        time.sleep(0.1)
    got = int(dmm.query(':TRAC:ACT? "defbuffer1"'))
    values: list[float] = []
    for start in range(1, got + 1, 5000):
        values += [float(v) for v in
                   dmm.query(f':TRAC:DATA? {start}, {min(start + 4999, got)}, "defbuffer1", READ, REL').split(",")]
    v = np.asarray(values).reshape(-1, 2)
    # LoopUntilEvent fills the buffer as a ring before the trigger: storage order is not time order - sort by the
    # relative time stamp (found 2026-10-07: unsorted records jump in time where the ring wrapped)
    return v[np.argsort(v[:, 1], kind="stable"), 0]


def analyse(x: np.ndarray, rising: bool, label: str) -> dict:
    """The edge found in the data (the half-level crossing), the level before and after, and every excursion more
    than 0.2 V above the steady level within +-30 ms of the edge (a sense-relay gap shows as one)."""
    us = 1e6 / RATE
    half = 0.5 * (np.percentile(x, 99) + np.percentile(x, 1))
    cross = np.flatnonzero((x[:-1] <= half) & (x[1:] > half)
                           ) if rising else np.flatnonzero((x[:-1] > half) & (x[1:] <= half))
    e = int(cross[0])
    level = float(np.median(x[e + 3000: e + 20000])) if rising else float(
        np.median(x[max(e - 20000, 0): max(e - 15000, 1)]))
    w0 = max(e - 3000, 0)
    win = x[w0: e + 3000]
    above = np.flatnonzero(win > level + 0.2)
    res = {"edge_ms": e * us / 1000, "level": level, "spike_V": None}
    if len(above):
        k = int(np.argmax(win))
        res.update(spike_V=float(win[k]), spike_at_ms=(
            k + w0 - e) * us / 1000, spike_us=len(above) * us)
        print(f"  {label}: level {level:.3f} V; above level+0.2 V for {len(above) * us:5.0f} us around "
              f"{(above[0] + w0 - e) * us / 1000:+6.2f} ms, peak {win[k]:.3f} V at {(k + w0 - e) * us / 1000:+6.2f} ms")
    else:
        print(
            f"  {label}: level {level:.3f} V; nothing above level+0.2 V within +-30 ms of the edge")
    return res


def main() -> int:
    ap = argparse.ArgumentParser(description=(__doc__ or "").split("\n\n")[0])
    ap.add_argument("--volts", type=float, default=5.0)
    ap.add_argument("--loads", default="cr:10,cc:0.5",
                    help="mode:level pairs (cr ohm / cc A)")
    ap.add_argument("--repeat", type=int, default=3)
    ap.add_argument("--csv-prefix", default=None)
    a = ap.parse_args()
    try:
        with Dmm6500(timeout=30) as dmm, Dl3021() as load:
            dmm.checked(':SENS:DIG:FUNC "VOLT"')
            dmm.checked(":SENS:DIG:VOLT:RANG 10")
            dmm.checked(f":SENS:DIG:VOLT:SRAT {RATE}")
            dmm.checked(f':TRAC:POIN {POINTS}, "defbuffer1"')
            dmm.checked(":SENS:DIG:VOLT:ATR:MODE EDGE")
            for pair in a.loads.split(","):
                mode, level = pair.split(":")
                load.off()
                load.set(mode, float(level))
                if mode == "cr" and float(level) <= 15:
                    load.checked(":SOUR:RES:RANG 15")
                tui("off", f"set={a.volts:g},0.8", seconds=1).wait(30)
                load.on()  # sinks nothing until the output comes on
                time.sleep(0.5)
                label = f"{mode.upper()} {level}"

                for n in range(a.repeat):
                    arm(dmm, a.volts / 2, "RIS")
                    time.sleep(0.4)  # the pre-trigger part fills
                    # switches on, keeps the link alive while we fetch
                    holder = tui("on", seconds=25)
                    x_on = fetch(dmm)
                    analyse(x_on, True, f"{label} ON  #{n + 1}")
                    arm(dmm, a.volts / 2, "FALL")
                    time.sleep(0.4)
                    holder.terminate()
                    holder.wait(10)
                    tui("off", seconds=2).wait(30)
                    x_off = fetch(dmm)
                    analyse(x_off, False, f"{label} OFF #{n + 1}")
                load.off()
                if a.csv_prefix:
                    for name, x in (("on", x_on), ("off", x_off)):
                        np.savetxt(f"{a.csv_prefix}_{mode}{level}_{name}.csv", x, fmt="%.7e",
                                   header=f"volts, {RATE} samples/s, {PRE} % pre-trigger, load {mode} {level}")
            dmm.write(":ABOR")
    finally:
        try:
            with Dl3021() as load:
                load.off()
        except Exception as e:  # noqa: BLE001
            print(f"!! could not switch the load off: {e}", file=sys.stderr)
        tui("off", "set=0,0.01", seconds=1).wait(30)
        print("load off, PSU output off")
    return 0


if __name__ == "__main__":
    sys.exit(main())
