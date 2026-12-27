#!/usr/bin/env python3
"""Load-transient response of the psu302 on the MDO3014 (plan A1/D1): the DL3021A steps its current, CH1 sees X2.

    python3 -B host/bench_scope_transient.py [--volts 5] [--steps 0.1:0.5] [--slew max] [--out-prefix cal_runs/...]

Wiring: CH1 1:1 on X2 (BNC-banana), the DL3021A on X2, its rear Imon OUT (0-10 V = 0..full scale of the current
range per the User's Guide - measured ~0.18 V/A on the 4 A range, so the script calibrates it at both levels; Imon_EXT
on in its system menu, no SCPI for it) on CH4 by BNC.
The load runs its transient generator (CONT, 50 %, a period that is no multiple of 100 us, so its own 10 kHz line
does not average in). One long Hi-Res record of both (200 ms at 50 MS/s, AC / 20 MHz on CH1); the edges are
found in the 20 us-smoothed Imon and CH1 is averaged around each - a scope trigger on Imon jitters by ~200 us
(even with HF reject), which smears the step. Per edge: the step in A (CH4, scale from the range),
its 10-90 % time, the output's deviation peak and when, and the time until it stays within 1 mV / 0.2 mV of its
final level. Ends with the transient off, the load input off and the PSU output off (also on an error or Ctrl-C).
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
sys.path.insert(0, str(REPO.parent / "tools" / "load"))
from dl3021 import Dl3021  # noqa: E402
from mdo3000 import Mdo3000, write_npy  # noqa: E402

TUI = REPO / "build_tui" / "psu302_tui"


def settle_time(t: np.ndarray, v: np.ndarray, final: float, band: float) -> float:
    """Time after 0 from which v stays within final +- band (0 if it never leaves the band)."""
    after = t >= 0
    outside = np.flatnonzero(after & (np.abs(v - final) > band))
    return float(t[outside[-1]]) if len(outside) else 0.0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--volts", type=float, default=5.0)
    ap.add_argument("--steps", default="0.1:0.5",
                    help="low:high A, comma separated")
    ap.add_argument("--slew", default="MAX",
                    help="load slew A/us, or MAX/MIN/DEF")
    ap.add_argument("--period-ms", type=float, default=2.03)
    ap.add_argument("--tdiv", type=float, default=20e-3,
                    help="200 ms record = ~100 edges each way")
    ap.add_argument("--record", type=int, default=10_000_000)
    ap.add_argument("--pre-us", type=float, default=400)
    ap.add_argument("--post-us", type=float, default=600)
    ap.add_argument("--scale", type=float, default=5e-3, help="CH1 V/div")
    ap.add_argument("--out-prefix")
    a = ap.parse_args()

    s = Mdo3000("192.168.1.189", timeout=30)
    keep = None
    try:
        with Dl3021() as load:
            s.channel(1, scale=a.scale, coupling="AC", bandwidth=20e6, termination="1M", probe_gain=1, offset=0,
                      position=0)
            s.channel(4, scale=50e-3, coupling="DC", bandwidth=20e6, termination="1M", probe_gain=1, offset=0,
                      position=-3)
            for pair in a.steps.split(","):
                lo, hi = (float(x) for x in pair.split(":"))
                subprocess.run([str(TUI), "--dump", f"set={a.volts:g},{hi + 0.3:.2f}", "on", "seconds=1.2"],
                               capture_output=True, timeout=30)
                keep = subprocess.Popen([str(TUI), "--dump", "seconds=300"], stdout=subprocess.DEVNULL,
                                        stderr=subprocess.DEVNULL)
                load.checked(":SOUR:TRAN 0")
                load.checked(f":SOUR:CURR:SLEW {a.slew}")
                # Imon's scale, measured: static lo and hi, the CH4 mean against the load's own reading
                s.acquisition("HIRES")
                imon = []
                for amps in (lo, hi):
                    load.set("cc", amps)
                    load.on()
                    time.sleep(0.5)
                    s.single(timeout=10, force_after=0)
                    imon.append((float(load.query(":MEAS:CURR?")),
                                float(np.mean(s.waveform(4).volts))))
                    s.run()
                amps_per_volt = (imon[1][0] - imon[0][0]) / \
                    (imon[1][1] - imon[0][1])
                trig_v = (imon[0][1] + imon[1][1]) / 2
                print(f"Imon: {imon[0][1] * 1e3:.1f} mV at {imon[0][0]:.4f} A, {imon[1][1] * 1e3:.1f} mV at "
                      f"{imon[1][0]:.4f} A -> {1 / amps_per_volt:.4f} V/A, trigger {1e3 * trig_v:.1f} mV", flush=True)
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
                time.sleep(1.0)
                slew = load.query(":SOUR:CURR:SLEW?")
                # one long record, edges found in it afterwards: a scope trigger on Imon jitters by ~200 us
                s.timebase(a.tdiv, record=a.record, pre_percent=0)
                s.single(timeout=30, force_after=0)
                v = s.waveform(1)
                i = s.waveform(4)
                s.run()
                y = np.asarray(v.volts)
                amps = imon[0][0] + (np.asarray(i.volts) -
                                     imon[0][1]) * amps_per_volt
                dt = v.dt
                if a.out_prefix:
                    write_npy(
                        f"{a.out_prefix}_{lo:g}_{hi:g}_raw_v.npy", v.volts)
                    write_npy(f"{a.out_prefix}_{lo:g}_{hi:g}_raw_i.npy", amps)
                smooth = np.convolve(amps, np.ones(
                    int(20e-6 / dt)) / int(20e-6 / dt), mode="same")
                mid = (lo + hi) / 2
                above = smooth > mid
                cross = np.flatnonzero(above[1:] != above[:-1]) + 1
                # the load's current ramps over ~300 us whatever its slew setting: keep the first crossing of an
                # edge whose level 400 us before / after is clearly lo / hi
                w = int(400e-6 / dt)
                n_pre, n_post = int(
                    a.pre_us * 1e-6 / dt), int(a.post_us * 1e-6 / dt)
                for slope, rising in (("rise", True), ("fall", False)):
                    ks: list[int] = []
                    for k in cross:
                        if (max(n_pre, w) <= k < len(y) - max(n_post, w) and above[k] == rising
                                and abs(smooth[k - w] - (lo if rising else hi)) < 0.25 * (hi - lo)
                                and abs(smooth[k + w] - (hi if rising else lo)) < 0.25 * (hi - lo)
                                and (not ks or k - ks[-1] > 2 * w)):
                            ks.append(int(k))
                    if len(ks) < 5:
                        raise RuntimeError(f"only {len(ks)} {slope} edges in the record ({len(cross)} crossings of "
                                           f"{mid:.3f} A; smoothed Imon 1/50/99 % {np.percentile(smooth, [1, 50, 99])} A, dt {dt})")
                    yy = np.mean([y[k - n_pre:k + n_post] for k in ks], axis=0)
                    ii = np.mean([amps[k - n_pre:k + n_post]
                                 for k in ks], axis=0)
                    t = (np.arange(len(yy)) - n_pre) * dt
                    pre = t < -300e-6
                    end = t > t[-1] - 50e-6
                    base, final = float(yy[pre].mean()), float(yy[end].mean())
                    i0, i1 = float(ii[pre].mean()), float(ii[end].mean())
                    k10 = np.flatnonzero((ii - i0) / (i1 - i0) > 0.1)[0]
                    k90 = np.flatnonzero((ii - i0) / (i1 - i0) > 0.9)[0]
                    dev = yy - final
                    kpk = int(np.argmax(np.abs(dev) * (t >= -300e-6)))
                    print(f"{lo:g}->{hi:g} A {'up  ' if rising else 'down'} (slew {slew} A/us, {len(ks)} edges): "
                          f"current {i0:.3f} -> {i1:.3f} A, 10-90 % {1e6 * (t[k90] - t[k10]):.1f} us | output step "
                          f"{1e3 * (final - base):+.3f} mV, peak {1e3 * dev[kpk]:+.2f} mV at {1e6 * t[kpk]:.1f} us, "
                          f"within 1 mV after {1e6 * settle_time(t, yy, final, 1e-3):.1f} us, 0.2 mV after "
                          f"{1e6 * settle_time(t, yy, final, 2e-4):.1f} us | clipped {v.clipped}/{i.clipped}",
                          flush=True)
                    if a.out_prefix:
                        write_npy(
                            f"{a.out_prefix}_{lo:g}_{hi:g}_{slope}_v.npy", yy)
                        write_npy(
                            f"{a.out_prefix}_{lo:g}_{hi:g}_{slope}_i.npy", ii)
                load.checked(":SOUR:TRAN 0")
                load.off()
                keep.terminate()
                keep.wait(timeout=10)
                keep = None
    finally:
        try:
            with Dl3021() as load:
                load.checked(":SOUR:TRAN 0")
                load.off()
        except Exception as e:  # noqa: BLE001
            print(f"!! could not switch the load off: {e}", file=sys.stderr)
        if keep:
            keep.terminate()
            keep.wait(timeout=10)
        subprocess.run([str(TUI), "--dump", "off", "seconds=1"],
                       capture_output=True, timeout=30)
        s.run()
        s.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
