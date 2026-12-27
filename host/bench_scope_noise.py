#!/usr/bin/env python3
"""Output noise of the psu302, 20 Hz - 20 MHz, with the MDO3014 on X2 (plan D1).

    python3 -B host/bench_scope_noise.py [--points off,0.5,1,2,5] [--limit 1.0] [--out-prefix cal_runs/...]

Wiring: scope CH1 1:1 (`--ch`, `--attenuation 10` for a 10x probe: floor x10; ground on X2-), the power resistor on X2 as the load, the board's
SWD through the isolator (without it the scope's earth loops through the current shunt - psu302/CLAUDE.md).
"off" is the floor in place: output off, X2 held by the resistor, the same leads and loop as the real points.

Per point two records, AC coupled, 1 MOhm, 20 MHz limit, Hi-Res (tools/scope/mdo3000.py):
  hf: 1 ms/div x 1M points = 100 MS/s, 10 ms  -> 20 kHz-20 MHz bands and the p-p at 20 MHz bandwidth
  lf: 100 ms/div x 1M points = 1 MS/s, 1 s   -> 20 Hz-20 kHz band and the mains / dither lines
Total = sqrt(lf 20 Hz-20 kHz^2 + hf 20 kHz-20 MHz^2). The scale starts at 1 mV/div and doubles while a record clips.
The scope's own floor (internal 50 ohm): 75 uV rms at 20 MHz, Hi-Res (kvasir-bench-hardware).
The output is switched off at the end, also on an error or Ctrl-C.
"""
from __future__ import annotations

import argparse
import json
import re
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
STATUS = re.compile(
    r"^status out=(\d) cc=(\d) cv=(\d) uV=(-?\d+) uA=(-?\d+) .*heatsink=(-?\d+) .*faults=(0x[0-9a-f]+)")
BANDS = [(20, 2e4, "lf"), (2e4, 2e5, "hf"), (2e5, 2e6, "hf"), (2e6, 2e7, "hf")]
LINES_HZ = [50, 100, 150, 10_000, 12_500, 50_000]


class Board:
    """Keeps the output on (and the link alive) in the background while the scope records."""

    def __init__(self, volts: float, amps: float, seconds: float) -> None:
        self.out = ""
        self.t = threading.Thread(
            target=self._run, args=(volts, amps, seconds))
        self.t.start()

    def _run(self, volts: float, amps: float, seconds: float) -> None:
        self.out = subprocess.run([str(TUI), "--dump", f"set={volts},{amps}", "on", f"seconds={seconds:g}"],
                                  capture_output=True, text=True).stdout

    def reports(self) -> list[re.Match]:
        self.t.join()
        return [m for m in (STATUS.match(line) for line in self.out.splitlines()) if m]


def off() -> None:
    subprocess.run([str(TUI), "--dump", "off", "seconds=1.5"],
                   capture_output=True, text=True, timeout=30)


def spectrum(v: np.ndarray, dt: float) -> tuple[np.ndarray, np.ndarray]:
    """Power per bin in V^2 (one-sided, Hann window, sums to the variance)."""
    ac = v - v.mean()
    w = np.hanning(len(ac))
    x = np.fft.rfft(ac * w)
    p = 2 * np.abs(x) ** 2 / (len(ac) ** 2 * np.mean(w ** 2))
    p[0] = 0
    return np.fft.rfftfreq(len(ac), dt), p


def band_rms(f: np.ndarray, p: np.ndarray, lo: float, hi: float) -> float:
    return float(np.sqrt(p[(f >= lo) & (f < hi)].sum()))


def line_rms(f: np.ndarray, p: np.ndarray, hz: float) -> float:
    """A sine's rms from its bin and the two beside it (the Hann window spreads it over 3)."""
    k = int(round(hz / f[1]))
    return float(np.sqrt(p[max(k - 2, 1):k + 3].sum()))


def record(s: Mdo3000, kind: str, ch: int, attenuation: float) -> tuple[np.ndarray, float, float]:
    tdiv = 1e-3 if kind == "hf" else 0.1
    scale = 1e-3 * attenuation  # the scope's floor: 1 mV/div x probe attenuation
    while True:
        s.channel(ch, scale=scale)
        s.timebase(tdiv, record=1_000_000, pre_percent=50)
        s.single(timeout=10, force_after=0)
        wf = s.waveform(ch)
        s.run()
        if wf.clipped == 0 or scale >= 64e-3 * attenuation:
            return np.asarray(wf.volts), wf.dt, scale
        scale *= 2


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--points", default="off,0.5,1,2,5",
                    help="'off' or volts, comma separated")
    ap.add_argument("--limit", type=float, default=1.0,
                    help="current limit, A")
    ap.add_argument("--max-heatsink", type=int, default=55)
    ap.add_argument(
        "--out-prefix", help="saves <prefix>_<point>_{hf,lf}.npy and <prefix>.json")
    ap.add_argument("--scope", default="192.168.1.189")
    ap.add_argument("--ch", type=int, default=1)
    ap.add_argument("--attenuation", type=float,
                    default=1, help="probe: 1 or 10")
    a = ap.parse_args()

    results = []
    s = Mdo3000(a.scope, timeout=20)
    try:
        s.channel(a.ch, scale=1e-3 * a.attenuation, coupling="AC", bandwidth=20e6, termination="1M",
                  probe_gain=1 / a.attenuation, offset=0, position=0)
        s.acquisition("HIRES")
        for point in a.points.split(","):
            volts = None if point == "off" else float(point)
            board = Board(volts, a.limit, 20) if volts is not None else None
            # relay sequence + 1 V/ms ramp + settle
            time.sleep(4 if board else 0)
            res: dict = {"point": point}
            for kind in ("hf", "lf"):
                v, dt, scale = record(s, kind, a.ch, a.attenuation)
                f, p = spectrum(v, dt)
                res[kind] = {"dt": dt, "scale": scale, "rms": float(
                    np.std(v)), "pp": float(np.ptp(v))}
                for lo, hi, k in BANDS:
                    if k == kind:
                        res[f"{lo:g}-{hi:g}"] = band_rms(f, p, lo, hi)
                if kind == "lf":
                    res["lines"] = {hz: line_rms(f, p, hz) for hz in LINES_HZ}
                    top = np.argsort(p[f >= 20])[::-1][:6]
                    res["top_lf"] = [(float(f[f >= 20][i]), float(
                        np.sqrt(p[f >= 20][i]))) for i in top]
                else:
                    sel = f >= 2e4
                    top = np.argsort(p[sel])[::-1][:6]
                    res["top_hf"] = [(float(f[sel][i]), float(
                        np.sqrt(p[sel][i]))) for i in top]
                if a.out_prefix:
                    write_npy(f"{a.out_prefix}_{point}_{kind}.npy", v)
            if board:
                reps = board.reports()
                on = [m for m in reps if m[1] == "1"]
                if not on:
                    raise RuntimeError(
                        f"{point} V: the output never reported on: {reps[-1:]}")
                last = on[-1]
                res.update(board_V=int(last[4]) / 1e6, board_A=int(last[5]) / 1e6, cv=int(last[3]),
                           heatsink=int(last[6]), faults=last[7])
                if last[7] != "0x00" or any(m[7] != "0x00" for m in on):
                    raise RuntimeError(f"{point} V: faults {last[7]}")
            res["total_20Hz_20MHz"] = float(
                np.sqrt(sum(res[f"{lo:g}-{hi:g}"] ** 2 for lo, hi, _ in BANDS)))
            results.append(res)
            u = 1e6
            print(f"{point:>4}: {res.get('board_V', 0):7.4f} V {1e3 * res.get('board_A', 0):6.1f} mA  "
                  f"total {u * res['total_20Hz_20MHz']:6.1f} uV rms | 20-20k {u * res['20-20000']:5.1f}  "
                  f"20k-200k {u * res['20000-200000']:5.1f}  0.2-2M {u * res['200000-2e+06']:5.1f}  "
                  f"2-20M {u * res['2e+06-2e+07']:5.1f} | p-p(20 MHz) {1e3 * res['hf']['pp']:5.2f} mV  "
                  f"scale {1e3 * res['hf']['scale']:g}/{1e3 * res['lf']['scale']:g} mV/div"
                  + (f"  hs {res['heatsink']} degC" if board else ""), flush=True)
            print("      lines: " + ", ".join(f"{hz:g} Hz {u * r:.1f}" for hz, r in res["lines"].items())
                  + " uV | top lf: " +
                  ", ".join(f"{hz:.0f} Hz {u * r:.1f}" for hz,
                            r in res["top_lf"][:4])
                  + " | top hf: " +
                  ", ".join(
                f"{hz / 1e3:.1f} kHz {u * r:.1f}" for hz, r in res["top_hf"][:4]),
                flush=True)
            if board and res["heatsink"] > a.max_heatsink:
                raise RuntimeError(
                    f"heatsink {res['heatsink']} degC above {a.max_heatsink}")
    finally:
        off()
        s.run()
        s.close()
    if a.out_prefix:
        Path(f"{a.out_prefix}.json").write_text(json.dumps(results, indent=1))
    return 0


if __name__ == "__main__":
    sys.exit(main())
