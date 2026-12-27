#!/usr/bin/env python3
"""Load-transient response of the psu302: the DL3021A steps its current, the DMM6500 digitizes X2.

    python3 host/bench_transient.py [--volts 0.9] [--steps 0.1:0.5,0.1:1.0] [--csv-prefix cal_runs/transient]

Setup A of plans/psu302_bench_tests: DMM voltage jacks and the load both on X2. The DMM's digitizer is DC coupled, so
the output is set low enough for its 1 V range (default 0.9 V, ~30 uV a step). The load runs its transient generator
(DL3000 Programming Guide ch. 2: :SOUR:CURR:TRAN:MODE CONT, ALEVel high, BLEVel low, PERiod in ms, ADUTy in %,
:TRIG:SOUR BUS + :TRIG, :SOUR:TRAN ON), 10 ms period, 50 % duty. The DMM records 100 000 samples at 1 MS/s (10
periods); the record is folded at the period (searched +-2000 ppm: the load's clock is its own), and on the averaged
step: the dip after the up-step, the overshoot after the down-step, the time back to within 1 mV and 0.2 mV.
Ends with the transient off, the load input off and the PSU output off (also on an error or Ctrl-C).
"""
from __future__ import annotations

import argparse
import re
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
STATUS = re.compile(
    r"^status out=(\d) .* heatsink=(-?\d+) .*faults=(0x[0-9a-f]+)")
RATE = 1_000_000
N = 100_000


def psu(*args: str, seconds: float = 0.5) -> tuple[int, int, int]:
    out = subprocess.run([str(TUI), "--dump", *args, f"seconds={seconds:g}"], capture_output=True, text=True,
                         timeout=seconds + 30)
    rs = [m for m in (STATUS.match(l) for l in out.stdout.splitlines()) if m]
    if out.returncode != 0 or not rs:
        raise RuntimeError(
            f"psu302_tui --dump {' '.join(args)}: exit {out.returncode}\n{out.stdout}{out.stderr}")
    return int(rs[-1][1]), int(rs[-1][2]), int(rs[-1][3], 16)


def record(dmm: Dmm6500) -> np.ndarray:
    dmm.checked(':TRAC:CLE "defbuffer1"')
    dmm.query(':READ:DIG? "defbuffer1"')
    got = int(dmm.query(':TRAC:ACT? "defbuffer1"'))
    samples: list[float] = []
    for start in range(1, got + 1, 5000):
        samples += [float(v) for v in
                    dmm.query(f':TRAC:DATA? {start}, {min(start + 4999, got)}, "defbuffer1", READ').split(",")]
    x = np.asarray(samples)
    if np.any(np.abs(x) > 1e30):
        raise RuntimeError(
            "the DMM went over range (the 1 V digitize range): lower --volts")
    return x


# 2 us bins: every bin gets samples at any searched period (1 us bins left some empty, read as 0 V)
BIN_US = 2


def fold(x: np.ndarray, period_us: float) -> np.ndarray:
    """The record averaged over its periods in BIN_US bins, searched +-2000 ppm for the profile with the most
    variance (a smeared step has less). Returns volts per bin."""
    t = np.arange(len(x))
    n = int(round(period_us / BIN_US))
    best: tuple[float, np.ndarray] | None = None
    for ppm in np.arange(-2000, 2001, 20):
        p = period_us * (1 + ppm * 1e-6)
        b = np.floor((t % p) / p * n).astype(int)
        cnt = np.bincount(b, None, n)
        if cnt.min() == 0:
            continue
        prof = np.bincount(b, x, n) / cnt
        score = float(prof.var())
        if best is None or score > best[0]:
            best = (score, prof)
    if best is None:
        raise RuntimeError("folding: empty bins at every searched period")
    return best[1]


def settle(dev: np.ndarray, threshold: float) -> float:
    """Microseconds after the step until |dev| stays within threshold (dev in BIN_US bins)."""
    outside = np.flatnonzero(np.abs(dev) > threshold)
    return float((outside[-1] + 1) * BIN_US) if len(outside) else 0.0


def analyse(prof: np.ndarray, label: str) -> None:
    n = len(prof)
    # the edges: the largest rising and falling jumps of the smoothed profile (the load steps its current)
    sm = np.convolve(np.r_[prof[-3:], prof, prof[:3]],
                     np.ones(3) / 3, mode="same")[3:3 + n]
    d = np.diff(np.r_[sm, sm[0]])
    down = int(np.argmin(d))   # the output dips: the current stepped up
    up = int(np.argmax(d))     # the output rises: the current stepped down
    for name, edge, other in (("current up   (output dips)", down, up), ("current down (overshoot)", up, down)):
        span = (other - edge) % n  # until the next edge
        seg = np.roll(prof, -edge)[:span]
        # the last fifth before the next edge
        settled = seg[int(span * 0.8):].mean()
        # the level before the step
        before = np.roll(prof, -edge)[-int(n * 0.1):].mean()
        dev = seg - settled
        peak = dev[np.argmax(np.abs(dev[: max(span // 2, 1)]))]
        print(f"  {label} {name}: peak {1e3 * peak:+7.2f} mV, step in the level {1e3 * (settled - before):+7.3f} mV, "
              f"back within 1 mV after {settle(dev[: span // 2], 1e-3):6.0f} us, within 0.2 mV after "
              f"{settle(dev[: span // 2], 2e-4):6.0f} us")


def main() -> int:
    ap = argparse.ArgumentParser(description=(__doc__ or "").split("\n\n")[0])
    ap.add_argument("--volts", type=float, default=0.9)
    ap.add_argument("--steps", default="0.1:0.5,0.1:1.0",
                    help="low:high pairs in A")
    ap.add_argument("--period-ms", type=float, default=10.0)
    ap.add_argument("--max-heatsink", type=int, default=60)
    ap.add_argument("--csv-prefix", default=None)
    a = ap.parse_args()
    try:
        with Dmm6500(timeout=30) as dmm, Dl3021() as load:
            dmm.checked(':SENS:DIG:FUNC "VOLT"')
            dmm.checked(":SENS:DIG:VOLT:RANG 1")
            dmm.checked(f":SENS:DIG:VOLT:SRAT {RATE}")
            dmm.checked(f":SENS:DIG:COUN {N}")
            for pair in a.steps.split(","):
                lo, hi = (float(v) for v in pair.split(":"))
                out, heatsink, faults = psu(
                    f"set={a.volts:g},{hi + 0.3:.2f}", "on", seconds=1.2)
                # the board's link-loss timeout is 5 s; reading 100 000 samples back takes longer: a TUI dump
                # in the background keeps the link alive for the whole step
                keepalive = subprocess.Popen([str(TUI), "--dump", "seconds=120"], stdout=subprocess.DEVNULL,
                                             stderr=subprocess.DEVNULL)
                if faults or heatsink > a.max_heatsink:
                    raise RuntimeError(
                        f"before {pair}: heatsink {heatsink} degC, faults {faults:#04x}")
                load.checked(":SOUR:TRAN 0")
                load.set("cc", lo)
                load.checked(":SOUR:CURR:TRAN:MODE CONT")
                load.checked(f":SOUR:CURR:TRAN:ALEV {hi}")
                load.checked(f":SOUR:CURR:TRAN:BLEV {lo}")
                load.checked(f":SOUR:CURR:TRAN:PER {a.period_ms}")
                load.checked(":SOUR:CURR:TRAN:ADUT 50")
                load.checked(":TRIG:SOUR BUS")
                load.on()
                load.checked(":SOUR:TRAN 1")
                load.write(":TRIG")
                time.sleep(1.5)
                x = record(dmm)
                load.checked(":SOUR:TRAN 0")
                load.off()
                keepalive.terminate()
                keepalive.wait(timeout=10)
                out, heatsink, faults = psu(seconds=1.2)
                label = f"{lo:g}<->{hi:g} A"
                print(f"{label}: mean {x.mean():.5f} V, p-p {1e3 * np.ptp(x):.2f} mV over the record, heatsink "
                      f"{heatsink} degC, faults {faults:#04x}", flush=True)
                if a.csv_prefix:
                    np.savetxt(f"{a.csv_prefix}_{lo:g}_{hi:g}A.csv", x, fmt="%.9e",
                               header=f"volts, {RATE} samples/s, load {lo}<->{hi} A, {a.period_ms} ms period")
                analyse(fold(x, a.period_ms * 1000), label)
    finally:
        try:
            with Dl3021() as load:
                load.checked(":SOUR:TRAN 0")
                load.off()
        except Exception as e:  # noqa: BLE001
            print(f"!! could not switch the load off: {e}", file=sys.stderr)
        try:
            psu("off", "set=0,0.01")
            print("PSU output off, 0 V / 10 mA")
        except Exception as e:  # noqa: BLE001
            print(
                f"!! could not switch the PSU output off: {e}", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
