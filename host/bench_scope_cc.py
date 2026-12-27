#!/usr/bin/env python3
"""CV -> CC takeover and the recovery, on the MDO3014: the DL3021A switches on demanding more than the limit.

    python3 -B host/bench_scope_cc.py [--volts 5] [--limit 0.5] [--demand 1.5] [--repeat 3]

Wiring: CH1 1:1 on X2 (DC, 1 V/div), the DL3021A on X2 in CC at --demand, its Imon OUT on CH4 (scale calibrated at
two static currents, as bench_scope_transient.py). The PSU runs at --volts with --limit; the load input switching on
drives it into CC (output collapses to limit x the load's input resistance), switching off lets it climb back to CV.
Per edge (10 ms record, 100 MS/s, 20 % before the trigger at half the output): the peak current (2 us smoothed) and
when the current is back within 5 % of the limit; on the way back the highest voltage over the set one and the
10-90 % time. Output and load off at the end (also on errors).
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
sys.path.insert(0, str(REPO.parent / "tools" / "load"))
from dl3021 import Dl3021  # noqa: E402
from mdo3000 import Mdo3000, write_npy  # noqa: E402

TUI = REPO / "build_tui" / "psu302_tui"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--volts", type=float, default=5.0)
    ap.add_argument("--limit", type=float, default=0.5)
    ap.add_argument("--demand", type=float, default=1.5)
    ap.add_argument("--repeat", type=int, default=3)
    ap.add_argument("--out-prefix")
    a = ap.parse_args()
    s = Mdo3000("192.168.1.189", timeout=30)
    keep = None
    try:
        with Dl3021() as load:
            load.off()
            load.checked(":SOUR:TRAN 0")
            load.checked(":SOUR:CURR:SLEW MAX")
            # one session switches on AND keeps the link alive: a second one started right after the first may
            # find the printer's socket still taken, and the board switches off after 5 s without a host
            keep = subprocess.Popen([str(TUI), "--dump", f"set={a.volts:g},{a.limit:g}", "on", "seconds=600"],
                                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            time.sleep(2.0)
            s.channel(1, scale=50e-3, coupling="DC", bandwidth=20e6, termination="1M", probe_gain=1, offset=0,
                      position=0)
            s.channel(4, scale=50e-3, coupling="DC", bandwidth=20e6, termination="1M", probe_gain=1, offset=0,
                      position=-4)
            s.acquisition("HIRES")
            s.timebase(1e-3, record=100_000, pre_percent=50)
            imon = []
            for amps in (0.1, a.limit * 0.8):  # inside the limit: the load sets the current
                load.set("cc", amps)
                load.on()
                # its own reading says 0 A for ~0.5 s after the input switches on
                time.sleep(1.5)
                s.single(timeout=10, force_after=0)
                imon.append((float(load.query(":MEAS:CURR?")),
                            float(np.mean(s.waveform(4).volts))))
                s.run()
                load.off()
            print(f"Imon calibration (A, V): {imon}", flush=True)
            apv = (imon[1][0] - imon[0][0]) / (imon[1][1] - imon[0][1])
            print(f"Imon {1 / apv:.4f} V/A", flush=True)
            s.channel(1, scale=1.0, position=-3)
            s.acquisition("SAMPLE")
            s.timebase(1e-3, record=1_000_000, pre_percent=20)
            load.set("cc", a.demand)
            time.sleep(1.0)
            for n in range(a.repeat):
                for slope, act in (("fall", load.on), ("rise", load.off)):
                    s.trigger_edge(1, a.volts / 2, slope)
                    # single() arms at once; the load switches after it
                    th = threading.Timer(0.5, act)
                    th.start()
                    ok = s.single(timeout=8)
                    th.join()
                    if not ok:
                        raise RuntimeError("no trigger")
                    v, i = s.waveform(1), s.waveform(4)
                    s.run()
                    t = v.t0 + np.arange(len(v.volts)) * v.dt
                    y = np.asarray(v.volts)
                    amps = imon[0][0] + \
                        (np.asarray(i.volts) - imon[0][1]) * apv
                    k = max(1, int(2e-6 / v.dt))
                    ism = np.convolve(amps, np.ones(k) / k, mode="same")
                    after = t >= 0
                    if slope == "fall":
                        ipk = float(ism[after].max())
                        out = np.flatnonzero(
                            after & (np.abs(ism - a.limit) > 0.05 * a.limit))
                        back = float(t[out[-1]]) if len(out) else 0.0
                        print(f"{n + 1} into CC: output {y[t < 0].mean():.3f} -> {y[t > t[-1] - 1e-3].mean():.3f} V, "
                              f"current peak {ipk:.3f} A ({ipk / a.limit:.2f} x limit) at "
                              f"{1e6 * t[after][np.argmax(ism[after])]:.0f} us, within 5 % of the limit after "
                              f"{1e6 * back:.0f} us, end {ism[t > t[-1] - 1e-3].mean():.3f} A | clipped "
                              f"{v.clipped}/{i.clipped}", flush=True)
                    else:
                        final = float(y[t > t[-1] - 1e-3].mean())
                        lo0 = float(y[t < 0].mean())
                        k10 = np.flatnonzero(
                            after & (y > lo0 + 0.1 * (final - lo0)))[0]
                        k90 = np.flatnonzero(
                            after & (y > lo0 + 0.9 * (final - lo0)))[0]
                        print(f"{n + 1} back to CV: {lo0:.3f} -> {final:.3f} V, max {y.max():.3f} V "
                              f"({1e3 * (y.max() - final):+.0f} mV), 10-90 % {1e6 * (t[k90] - t[k10]):.0f} us | "
                              f"clipped {v.clipped}", flush=True)
                    if a.out_prefix:
                        write_npy(
                            f"{a.out_prefix}_{n + 1}_{slope}_v.npy", v.volts)
                        write_npy(
                            f"{a.out_prefix}_{n + 1}_{slope}_i.npy", amps)
                    time.sleep(1.0)
    finally:
        try:
            with Dl3021() as load:
                load.off()
        except Exception as e:  # noqa: BLE001
            print(f"!! could not switch the load off: {e}", file=sys.stderr)
        if keep:
            keep.terminate()
            keep.wait(timeout=10)
        subprocess.run([str(TUI), "--dump", "off", "seconds=1"],
                       capture_output=True, timeout=30)
        s.channel(1, position=0)
        s.trigger_edge(1, 0, "rise")
        s.run()
        s.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
