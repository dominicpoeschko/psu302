#!/usr/bin/env python3
"""Mains ripple on the psu302 output towards dropout, seen by the MDO3014 on X2.

    python3 -B host/bench_scope_ripple.py [--currents 0.5,0.8] [--volts 10,12,13,14,14.5,15,15.5,16]

Wiring: CH1 1:1 on X2 (AC, 1 MOhm, 20 MHz limit, Hi-Res), the DL3021A on X2 in CC. Per point one 100 ms record at
10 MS/s (10 periods of 100 Hz): the 100/200/300 Hz lines and the rms of everything below 1 kHz, beside the board's
own output and input readings (the input is a mean - the ripple valley is what runs out first, psu302/CLAUDE.md
"Dropout"). The scale starts at 1 mV/div and doubles while a record clips. A point the board reports neither CV nor
CC for is in dropout. Ends with the load input and the output off (also on an error or Ctrl-C).
"""
from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent.parent / "tools" / "load"))
from bench_scope_noise import Board, off, spectrum, band_rms, line_rms  # noqa: E402
from dl3021 import Dl3021  # noqa: E402
from mdo3000 import Mdo3000  # noqa: E402


def capture(s: Mdo3000) -> tuple[np.ndarray, float, float]:
    scale = 1e-3
    while True:
        s.channel(1, scale=scale)
        s.single(timeout=10, force_after=0)
        wf = s.waveform(1)
        s.run()
        if wf.clipped == 0 or scale >= 0.5:
            return np.asarray(wf.volts), wf.dt, scale
        scale *= 2


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--currents", default="0.5,0.8")
    ap.add_argument("--volts", default="10,12,13,14,14.5,15,15.5,16")
    ap.add_argument("--max-heatsink", type=int, default=55)
    a = ap.parse_args()
    s = Mdo3000("192.168.1.189", timeout=30)
    try:
        with Dl3021() as load:
            s.channel(1, scale=1e-3, coupling="AC", bandwidth=20e6, termination="1M", probe_gain=1, offset=0,
                      position=0)
            s.acquisition("HIRES")
            s.timebase(10e-3, record=1_000_000, pre_percent=50)
            for amps in (float(x) for x in a.currents.split(",")):
                load.checked(":SOUR:TRAN 0")
                load.set("cc", amps)
                for volts in (float(x) for x in a.volts.split(",")):
                    board = Board(volts, amps + 0.3, 7)
                    time.sleep(1.5)
                    load.on()
                    time.sleep(1.5)
                    v, dt, scale = capture(s)
                    reps = board.reports()
                    load.off()
                    on = [m for m in reps if m[1] == "1"]
                    if not on:
                        raise RuntimeError(
                            f"{volts} V: the output never reported on")
                    last = on[-1]
                    if last[7] != "0x00":
                        raise RuntimeError(f"{volts} V: faults {last[7]}")
                    f, p = spectrum(v, dt)
                    mode = "CC" if last[2] == "1" else "CV" if last[3] == "1" else "--"
                    line = (f"{amps:.1f} A {volts:5.1f} V: board {int(last[4]) / 1e6:7.4f} V {int(last[5]) / 1e3:6.1f} mA"
                            f" {mode}  | 100/200/300 Hz {1e6 * line_rms(f, p, 100):7.1f} "
                            f"{1e6 * line_rms(f, p, 200):6.1f} {1e6 * line_rms(f, p, 300):6.1f} uV rms, <1 kHz "
                            f"{1e6 * band_rms(f, p, 20, 1e3):7.1f} uV, p-p {1e3 * np.ptp(v):6.2f} mV ({1e3 * scale:g} "
                            f"mV/div) | heatsink {last[6]}")
                    print(line, flush=True)
                    if int(last[6]) > a.max_heatsink:
                        raise RuntimeError(f"heatsink {last[6]} degC")
    finally:
        try:
            with Dl3021() as load:
                load.off()
        except Exception as e:  # noqa: BLE001
            print(f"!! could not switch the load off: {e}", file=sys.stderr)
        off()
        s.run()
        s.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
