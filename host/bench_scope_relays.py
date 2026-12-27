#!/usr/bin/env python3
"""Relay switching (plan A3) seen by the MDO3014 on X2: any spike the DMM's 100 kS/s could miss.

    python3 -B host/bench_scope_relays.py [--volts 5] [--limit 1] [--repeat 5] [--out-prefix cal_runs/...]

Scope CH1 1:1 on X2 (DC, 1 MOhm, full bandwidth, 2 V/div, 0 V two divisions above the bottom), 1M points over 40 ms
= 25 MS/s (10M would take 15 s to read while the link-loss timeout is 5 s), triggered on the output crossing half the level: rising with 20 % pre-trigger for switch-on, falling with
80 % for switch-off (the firmware ramps the DAC to 0 and waits 5 ms before the first coil moves). Per edge: the
highest voltage, how far it goes over the set level, and the 10-90 % time. Output off at the end, also on errors.
"""
from __future__ import annotations

import argparse
import subprocess
import sys
import threading
import time
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
REPO = HERE.parent
sys.path.insert(0, str(REPO.parent / "tools" / "scope"))
from mdo3000 import Mdo3000, write_npy  # noqa: E402

TUI = REPO / "build_tui" / "psu302_tui"


def tui(*args: str, seconds: float) -> None:
    subprocess.run([str(TUI), "--dump", *args, f"seconds={seconds:g}"], capture_output=True, text=True,
                   timeout=seconds + 30)


def edge(s: Mdo3000, slope: str, level: float, action) -> np.ndarray:
    s.trigger_edge(1, level, slope)
    s.timebase(4e-3, record=1_000_000,
               pre_percent=20 if slope == "rise" else 80)
    t = threading.Timer(0.8, action)
    t.start()
    try:
        if not s.single(timeout=8):
            raise RuntimeError("no trigger")
    finally:
        t.join()
    wf = s.waveform(1)
    if wf.clipped:
        raise RuntimeError(f"{wf.clipped} samples clipped")
    return np.asarray(wf.volts), wf.dt


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--volts", type=float, default=5.0)
    ap.add_argument("--limit", type=float, default=1.0)
    ap.add_argument("--repeat", type=int, default=5)
    ap.add_argument("--out-prefix")
    ap.add_argument("--scope", default="192.168.1.189")
    a = ap.parse_args()
    s = Mdo3000(a.scope, timeout=30)
    on_thread: list[threading.Thread] = []

    def switch_on() -> None:
        th = threading.Thread(target=tui, args=(
            f"set={a.volts},{a.limit}", "on"), kwargs={"seconds": 6})
        th.start()
        on_thread.append(th)

    try:
        s.channel(1, scale=2.0, coupling="DC", bandwidth="FULL", termination="1M", probe_gain=1, offset=0,
                  position=-3)
        s.acquisition("SAMPLE")
        for i in range(a.repeat):
            for slope in ("rise", "fall"):
                v, dt = edge(s, slope, a.volts / 2,
                             switch_on if slope == "rise" else lambda: tui("off", seconds=1))
                if slope == "rise":
                    # the on-session must end before the off one starts (one tui at a time)
                    on_thread[-1].join()
                n = len(v)
                level = float(np.median(
                    v[int(0.8 * n):])) if slope == "rise" else float(np.median(v[:int(0.1 * n)]))
                peak = float(v.max())
                lo, hi = 0.1 * level, 0.9 * level
                if slope == "rise":
                    t10 = np.flatnonzero(v > lo)[0]
                    t90 = np.flatnonzero(v > hi)[0]
                else:
                    t90 = np.flatnonzero(v < hi)[0]
                    t10 = np.flatnonzero(v < lo)[0]
                print(f"{i + 1} {'on ' if slope == 'rise' else 'off'}: level {level:7.4f} V  max {peak:7.4f} V "
                      f"(+{1e3 * (peak - level):6.1f} mV)  min {1e3 * v.min():7.1f} mV  10-90 % "
                      f"{1e3 * abs(t90 - t10) * dt:6.3f} ms", flush=True)
                if a.out_prefix:
                    write_npy(
                        f"{a.out_prefix}_{i + 1}_{'on' if slope == 'rise' else 'off'}.npy", v)
                time.sleep(1)
    finally:
        tui("off", seconds=1)
        s.trigger_edge(1, 0, "rise")
        s.run()
        s.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
