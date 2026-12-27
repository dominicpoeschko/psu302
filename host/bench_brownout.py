#!/usr/bin/env python3
"""The supply going and coming (brown-out, power-up) with the psu302's input on the DP821A: what X2 does.

    python3 -B host/bench_brownout.py [--vin 20] [--volts 5] [--load-amps 0.1]

Wiring: DP821A CH1 on X1 (already on: it powers the board), MDO3014 CH1 1:1 on X2, DL3021A on X2 (CC --load-amps
in the cases with the output on). The scope records each case in one 20 s window in Peak Detect (a spike shorter
than a sample still shows), DC 2 V/div. Cases:
  ramp-off  output off: the input ramps --vin -> 0 V and back (0.5 V steps every 0.1 s, then 4 s at 0 V)
  ramp-on   output on at --volts: the same ramp
  hard-on   output on: the DP821A output switched off for 3 s and on again (as fast as it can)
  manual    output on, nothing driven: someone switches the real supply (the transformer's mains) off and on;
            the scope waits up to 10 min for the output to fall (20 % of --window before it) - the DP821A is not
            used, X1 may be on the transformer
Reported per case: X2's highest and lowest sample and the highest after the input went (the output must never rise
above the set level, and stay ~0 V after the board restarts: it boots with the output off). After each case the
board must answer again (the boot report reads the reset cause). The input is back at --vin at the end.
"""
from __future__ import annotations

import argparse
import contextlib
import subprocess
import sys
import threading
import time
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
REPO = HERE.parent
for sub in ("scope", "load", "psu"):
    sys.path.insert(0, str(REPO.parent / "tools" / sub))
from dl3021 import Dl3021  # noqa: E402
from dp821 import Dp821  # noqa: E402
from mdo3000 import Mdo3000, write_npy  # noqa: E402

TUI = REPO / "build_tui" / "psu302_tui"
LOGDIR = REPO / "build" / "rtt_log" / "psu302_sanitize"


def boots() -> list[str]:
    log = max(LOGDIR.glob("*.rttlog"), key=lambda p: p.stat().st_mtime)
    return [x for x in log.read_text(errors="replace").splitlines() if "reset cause" in x]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--vin", type=float, default=20.0)
    ap.add_argument("--volts", type=float, default=5.0)
    ap.add_argument("--load-amps", type=float, default=0.1)
    ap.add_argument("--cases", default="ramp-off,ramp-on,hard-on")
    ap.add_argument("--window", type=float, default=20.0,
                    help="record length, s")
    ap.add_argument("--out-prefix")
    a = ap.parse_args()
    if a.vin > 25:
        raise SystemExit(
            "the board's input has a 30 V clamp: --vin 25 at most")
    s = Mdo3000("192.168.1.189", timeout=60)
    manual = a.cases == "manual"
    with contextlib.nullcontext() if manual else Dp821() as dp, Dl3021() as load:
        if not manual and not dp.is_on(1):
            raise SystemExit(
                "DP821A CH1 is off - it must power the board (X1) before this runs")
        if not manual:
            dp.set(1, a.vin, 1.0)
        s.channel(1, scale=2.0, coupling="DC", bandwidth=20e6, termination="1M", probe_gain=1, offset=0,
                  position=-3)
        s.channel(4, on=False)
        s.acquisition("PEAKDETECT")
        s.timebase(a.window / 10, record=1_000_000,
                   pre_percent=20 if manual else 0)
        try:
            for case in a.cases.split(","):
                n_boots = len(boots())
                tui = None
                if case != "ramp-off":
                    tui = subprocess.Popen([str(TUI), "--dump", f"set={a.volts:g},{a.load_amps + 0.3:.2f}", "on",
                                            f"seconds={a.window + 640 if manual else a.window + 40:g}"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                    time.sleep(2.0)
                    load.set("cc", a.load_amps)
                    load.on()
                t_gone = []

                def drive() -> None:
                    time.sleep(2.0)
                    if case == "manual":
                        print(f"   armed ({a.window:g} s record, 20 % before the output falls): switch the supply OFF, "
                              "wait ~5 s, ON again - within 10 min", flush=True)
                    elif case.startswith("ramp"):
                        v = a.vin
                        while v > 0:
                            v = max(0.0, v - 0.5)
                            dp.set(1, v, 1.0)
                            time.sleep(0.1)
                        t_gone.append(time.monotonic())
                        time.sleep(4.0)
                        while v < a.vin:
                            v = min(a.vin, v + 0.5)
                            dp.set(1, v, 1.0)
                            time.sleep(0.1)
                    else:
                        dp.off(1)
                        t_gone.append(time.monotonic())
                        time.sleep(3.0)
                        dp.on(1)
                        # the board lives on it: the with-block must not switch it off
                        dp.switched_on.discard(1)

                th = threading.Thread(target=drive)
                t0 = time.monotonic()
                th.start()
                if manual:   # wait for the output to fall, however long the person takes
                    s.trigger_edge(1, a.volts / 2, "fall")
                    s.single(timeout=600)
                else:
                    s.single(timeout=a.window + 40, force_after=0)
                th.join()
                wf = s.waveform(1)
                s.run()
                load.off()
                if tui:
                    tui.terminate()
                    tui.wait(timeout=10)
                v = np.asarray(wf.volts)
                t = np.arange(len(v)) * wf.dt
                # manual: where the output first fell
                below = np.flatnonzero(v < 0.5 * a.volts)
                k_gone = int(
                    (t_gone[0] - t0) / wf.dt) if t_gone else (int(below[0]) if len(below) else 0)
                late = v[k_gone:]
                print(f"{case}: X2 max {v.max():.3f} V, min {v.min():.3f} V; after the input went: max "
                      f"{late.max():.3f} V; last 2 s {v[t > t[-1] - 2].mean():.3f} V | clipped {wf.clipped}",
                      flush=True)
                if a.out_prefix:
                    write_npy(f"{a.out_prefix}_{case}.npy", wf.volts)
                time.sleep(6.0)  # the board boots, the printer reattaches
                new = boots()[n_boots:]
                print(f"   boots during the case: {len(new)}" + (f", last: {new[-1][-160:]}" if new else ""),
                      flush=True)
                st = subprocess.run([str(TUI), "--dump", "seconds=2"], capture_output=True, text=True,
                                    timeout=40).stdout.splitlines()
                last = [x for x in st if x.startswith("status")]
                print(
                    f"   board now: {last[-1] if last else 'NO STATUS'}", flush=True)
        finally:
            try:
                load.off()
            except Exception:  # noqa: BLE001
                pass
            if not manual:
                if not dp.is_on(1):
                    dp.on(1)
                    dp.switched_on.discard(1)
                dp.set(1, a.vin, 1.0)
            s.acquisition("SAMPLE")
            s.trigger_edge(1, 0, "rise")
            s.run()
            s.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
