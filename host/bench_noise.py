#!/usr/bin/env python3
"""Output noise of the psu302 with the DMM6500 on X2 (voltage jacks) and the DL3021A on X2 as the load.

    python3 host/bench_noise.py [--only acv|digitize] [--csv-prefix cal_runs/noise]

1. AC volts (true RMS, AC coupled, autorange - the 100 mV range for a quiet output, detector lower limit 30 Hz):
   noise + ripple in uV rms at the output, for: output off (the meter's own floor), 5 V unloaded, 5 V at 0.5 A and
   1 A, 14 V unloaded.
2. Digitize volts (1 MS/s, 16 bit, DC coupled - hence a 50 mV output, inside the 100 mV range), 100 000 samples =
   100 ms: rms and peak-to-peak around the mean, and the strongest spectral lines (numpy FFT), unloaded and at 0.1 A.
DMM6500 Reference Manual 13-105 (:DETector:BANDwidth 3/30/300 Hz), 13-129 (:SRATe 1000 to 1 000 000), 13-149/150
(:DIGitize:COUNt, :FUNCtion), :TRACe:DATA? (defbuffer1 holds 100 000).
Every step ends with the load input and the PSU output off (also on an error or Ctrl-C).
"""
from __future__ import annotations

import argparse
import re
import statistics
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


def psu(*args: str, seconds: float = 0.5) -> None:
    out = subprocess.run([str(TUI), "--dump", *args, f"seconds={seconds:g}"], capture_output=True, text=True,
                         timeout=seconds + 30)
    rs = [m for m in (STATUS.match(l) for l in out.stdout.splitlines()) if m]
    if out.returncode != 0 or not rs:
        raise RuntimeError(
            f"psu302_tui --dump {' '.join(args)}: exit {out.returncode}\n{out.stdout}{out.stderr}")
    if any(m[3] != "0x00" for m in rs):
        raise RuntimeError(f"board faults: {rs[-1].group(0)}")


def setup(load: Dl3021, volts: float | None, amps: float) -> None:
    """volts None = output off. The load in CC at `amps` (0 = input off)."""
    load.off()
    if volts is None:
        psu("off", "set=0,0.01")
        return
    psu(f"set={volts:g},{max(0.05, amps + 0.2):.2f}", "on")
    if amps > 0:
        load.set("cc", amps)
        load.on()


def acv(dmm: Dmm6500, load: Dl3021) -> None:
    print("1. AC volts (true RMS, AC coupled, autorange, detector from 30 Hz)")
    dmm.configure("acv")
    dmm.checked(":SENS:VOLT:AC:DET:BAND 30")
    for label, volts, amps in (("output off (meter floor)", None, 0.0), ("5 V, no load", 5.0, 0.0),
                               ("5 V, 0.5 A", 5.0, 0.5), ("5 V, 1.0 A", 5.0, 1.0), ("14 V, no load", 14.0, 0.0)):
        setup(load, volts, amps)
        time.sleep(3.0)
        vals = [dmm.read()[0] for _ in range(5)]
        rng = dmm.query(":SENS:VOLT:AC:RANG?")
        print(f"  {label:26} {1e6 * statistics.fmean(vals):9.1f} uV rms   (spread {1e6 * (max(vals) - min(vals)):6.1f},"
              f" range {float(rng):g} V)", flush=True)


def digitize(dmm: Dmm6500, load: Dl3021, csv_prefix: str | None) -> None:
    n = 100_000
    rate = 1_000_000
    print(
        f"2. digitize: 50 mV output, {rate // 1000} kS/s, {n} samples ({1e3 * n / rate:.0f} ms), 100 mV range")
    dmm.checked(':SENS:DIG:FUNC "VOLT"')
    dmm.checked(":SENS:DIG:VOLT:RANG 0.1")
    dmm.checked(f":SENS:DIG:VOLT:SRAT {rate}")
    dmm.checked(f":SENS:DIG:COUN {n}")
    # no loaded point: the DL3021A cannot sink at 50 mV - it went unstable (740 Hz) and the DMM over range (2026-10-06)
    for label, amps in (("no load", 0.0),):
        setup(load, 0.05, amps)
        time.sleep(3.0)
        dmm.checked(':TRAC:CLE "defbuffer1"')
        # makes the n readings, returns the last
        dmm.query(':READ:DIG? "defbuffer1"')
        got = int(dmm.query(':TRAC:ACT? "defbuffer1"'))
        samples: list[float] = []
        chunk = 5000
        for start in range(1, got + 1, chunk):
            end = min(start + chunk - 1, got)
            samples += [float(x) for x in dmm.query(
                f':TRAC:DATA? {start}, {end}, "defbuffer1", READ').split(",")]
        x = np.asarray(samples)
        # the DMM's overflow marker is +-9.9e37
        over = int(np.sum(np.abs(x) > 1e30))
        if over:
            print(
                f"  {label:8} {over} of {len(x)} samples over range - not evaluated")
            continue
        ac = x - x.mean()
        spec = np.abs(np.fft.rfft(ac * np.hanning(len(ac)))) * \
            2 / (len(ac) * 0.5)  # amplitude, Hann-corrected
        freqs = np.fft.rfftfreq(len(ac), 1 / rate)
        top = sorted(((spec[i], freqs[i]) for i in range(1, len(spec)) if spec[i] >= spec[max(i - 1, 1)]
                      and spec[i] >= spec[min(i + 1, len(spec) - 1)]), reverse=True)[:6]
        print(f"  {label:8} mean {1e3 * x.mean():8.3f} mV   rms {1e6 * ac.std():7.1f} uV   p-p {1e6 * np.ptp(ac):7.1f} uV"
              f"   ({len(x)} samples)")
        print("           strongest lines: " +
              ", ".join(f"{f:,.0f} Hz {1e6 * a:.1f} uV" for a, f in top), flush=True)
        if csv_prefix:
            path = f"{csv_prefix}_{label.replace(' ', '_').replace('.', 'p')}.csv"
            np.savetxt(path, x, fmt="%.9e", header=f"volts, {rate} samples/s")
            print(f"           -> {path}")


def floor(dmm: Dmm6500, csv_prefix: str | None) -> None:
    """The DMM alone, its leads shorted at their tips: the same AC-volts and digitize settings, nothing else touched."""
    print("floor: AC volts, 100 mV range, detector from 30 Hz")
    dmm.configure("acv", range_=0.1)
    dmm.checked(":SENS:VOLT:AC:DET:BAND 30")
    time.sleep(2.0)
    vals = [dmm.read()[0] for _ in range(5)]
    print(f"  {1e6 * statistics.fmean(vals):9.1f} uV rms   (spread {1e6 * (max(vals) - min(vals)):6.1f})")
    print("floor: digitize, 100 mV range, 1 MS/s, 100 000 samples")
    dmm.checked(':SENS:DIG:FUNC "VOLT"')
    dmm.checked(":SENS:DIG:VOLT:RANG 0.1")
    dmm.checked(":SENS:DIG:VOLT:SRAT 1000000")
    dmm.checked(":SENS:DIG:COUN 100000")
    dmm.checked(':TRAC:CLE "defbuffer1"')
    dmm.query(':READ:DIG? "defbuffer1"')
    got = int(dmm.query(':TRAC:ACT? "defbuffer1"'))
    samples: list[float] = []
    for start in range(1, got + 1, 5000):
        samples += [float(v) for v in
                    dmm.query(f':TRAC:DATA? {start}, {min(start + 4999, got)}, "defbuffer1", READ').split(",")]
    x = np.asarray(samples)
    ac = x - x.mean()
    spec = np.abs(np.fft.rfft(ac * np.hanning(len(ac)))) * 2 / (len(ac) * 0.5)
    f = np.fft.rfftfreq(len(ac), 1e-6)
    def band(lo, hi): return float(np.sqrt(np.sum((spec[(f >= lo) & (f < hi)] / np.sqrt(2)) ** 2 / 1.5)))  # noqa: E731
    lines = {hz: float(spec[int(round(
        hz / f[1])) - 1:int(round(hz / f[1])) + 2].max()) for hz in (50, 150, 248_000)}
    print(
        f"  mean {1e6 * x.mean():8.1f} uV   rms {1e6 * ac.std():7.1f} uV   p-p {1e6 * np.ptp(ac):7.1f} uV")
    print("  lines: " +
          ", ".join(f"{hz:,} Hz {1e6 * a:.1f} uV" for hz, a in lines.items()))
    print(f"  rms by band: <1 kHz {1e6 * band(1, 1e3):.1f}, 1-20 kHz {1e6 * band(1e3, 2e4):.1f}, "
          f"20-200 kHz {1e6 * band(2e4, 2e5):.1f}, >200 kHz {1e6 * band(2e5, 5e5):.1f} uV")
    if csv_prefix:
        np.savetxt(f"{csv_prefix}_floor.csv", x, fmt="%.9e",
                   header="volts, 1000000 samples/s, leads shorted")


def main() -> int:
    ap = argparse.ArgumentParser(description=(__doc__ or "").split("\n\n")[0])
    ap.add_argument("--only", choices=("acv", "digitize"))
    ap.add_argument("--floor", action="store_true",
                    help="the DMM alone, leads shorted: PSU and load untouched")
    ap.add_argument("--csv-prefix", default=None)
    a = ap.parse_args()
    if a.floor:
        with Dmm6500(timeout=30) as dmm:
            floor(dmm, a.csv_prefix)
            dmm.configure("dcv")
        return 0
    try:
        with Dmm6500(timeout=30) as dmm, Dl3021() as load:
            if a.only in (None, "acv"):
                acv(dmm, load)
            if a.only in (None, "digitize"):
                digitize(dmm, load, a.csv_prefix)
            load.off()
            dmm.configure("dcv")
    finally:
        try:
            psu("off", "set=0,0.01")
            print("PSU output off, 0 V / 10 mA")
        except Exception as e:  # noqa: BLE001
            print(
                f"!! could not switch the PSU output off: {e}", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
