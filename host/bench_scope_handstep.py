#!/usr/bin/env python3
"""A fast load step by hand: a power resistor plugged onto / pulled off X2 while the MDO3014 waits on CH1.

    python3 -B host/bench_scope_handstep.py [--volts 5] [--limit 1.2] [--window 20] [--out-prefix cal_runs/...]

The DL3021A can only ramp its current (~1.3 A/ms, psu302/CLAUDE.md); a contact closing by hand is a step in
microseconds (with bounce). CH1 1:1 on X2, AC coupled 20 mV/div, 20 MHz limit, Hi-Res, one --window long record
(10M points: 2 us at 20 s) - a trigger on the step fires on the leads' pickup. The plug-in and pull-off are the
largest falling / rising jumps in it. Per edge: the step, the extreme against the level before, and the time
until the output stays within 5 mV and 1 mV of its final level. The output keeps the link alive throughout and is off at the end.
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
sys.path.insert(0, str(REPO.parent / "tools" / "scope"))
from mdo3000 import Mdo3000, write_npy  # noqa: E402

TUI = REPO / "build_tui" / "psu302_tui"


def settle(t: np.ndarray, y: np.ndarray, final: float, band: float) -> float:
    out = np.flatnonzero((t >= 0) & (np.abs(y - final) > band))
    return float(t[out[-1]]) if len(out) else 0.0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--volts", type=float, default=5.0)
    ap.add_argument("--limit", type=float, default=1.2)
    ap.add_argument("--window", type=float, default=20)
    ap.add_argument("--out-prefix")
    a = ap.parse_args()
    s = Mdo3000("192.168.1.189", timeout=30)
    keep = subprocess.Popen([str(TUI), "--dump", f"set={a.volts:g},{a.limit:g}", "on", f"seconds={a.window + 90:g}"],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        time.sleep(2.0)
        s.channel(1, scale=20e-3, coupling="AC", bandwidth=20e6, termination="1M", probe_gain=1, offset=0,
                  position=0)
        s.channel(4, on=False)
        s.acquisition("HIRES")
        # a trigger on the step itself fires on the leads' pickup (even with HF reject): one long record instead,
        # the steps found in it - 20 s at 500 kS/s (2 us), Hi-Res
        s.timebase(a.window / 10, record=10_000_000, pre_percent=0)
        print(
            f"recording {a.window:g} s - plug in, wait, pull off", flush=True)
        s.single(timeout=a.window + 30, force_after=0)
        wf = s.waveform(1)
        s.run()
        y = np.asarray(wf.volts)
        dt = wf.dt
        t = np.arange(len(y)) * dt
        if a.out_prefix:
            write_npy(f"{a.out_prefix}_window.npy", wf.volts)
        # the edges: the largest jumps of the 10 us-smoothed record, one falling (plug-in), one rising (pull-off)
        k = max(1, int(10e-6 / dt))
        ys = np.convolve(y, np.ones(k) / k, mode="same")
        d = ys[2 * k:] - ys[:-2 * k]
        for what, idx in (("plug-in", int(np.argmin(d)) + k), ("pull-off", int(np.argmax(d)) + k)):
            w0, w1 = idx - int(200e-6 / dt), idx + int(3e-3 / dt)
            seg = y[max(w0, 0):w1]
            ts = t[max(w0, 0):w1] - t[idx]
            before = float(seg[ts < -50e-6].mean())
            final = float(seg[ts > ts[-1] - 500e-6].mean())
            j = int(np.argmin(seg)) if what == "plug-in" else int(np.argmax(seg))
            print(f"{what} at {t[idx]:.3f} s: step {1e3 * (final - before):+.1f} mV, extreme "
                  f"{1e3 * (seg[j] - before):+.1f} mV at {1e6 * ts[j]:+.0f} us, within 5 mV of the end after "
                  f"{1e6 * settle(ts, seg, final, 5e-3):.0f} us, 1 mV after {1e6 * settle(ts, seg, final, 1e-3):.0f} us",
                  flush=True)
            print("   " + " ".join(f"{x:g}us:{1e3 * (seg[np.searchsorted(ts, x * 1e-6)] - before):+.1f}"
                                   for x in (-50, 0, 4, 10, 20, 50, 100, 200, 500, 1000, 2000)) + " mV", flush=True)
    finally:
        keep.terminate()
        keep.wait(timeout=10)
        subprocess.run([str(TUI), "--dump", "off", "seconds=1"],
                       capture_output=True, timeout=30)
        s.trigger_edge(1, 0, "rise")
        s.run()
        s.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
