#!/usr/bin/env python3
"""Long run of the psu302 under load (plan A5): output, board reports and heatsink over --minutes.

    python3 -B host/bench_soak.py [--volts 10] [--amps 0.5] [--minutes 60] [--csv cal_runs/...]

Setup A: DMM6500 voltage jacks and the DL3021A (CC) on X2. One psu302_tui session holds the link for the whole run
(the board's status once a second, parsed at the end); the DMM reads DC volts at NPLC 10 every --interval s. Stops
early on a fault, the output switching off, or the heatsink above --max-heatsink. At the end: the DMM's spread and
drift, the board's reports (count, faults, CV the whole time), and the sanitizer's report count over the probe
(`kvasir_bench.py ub`). Load and output off at the end (also on errors or Ctrl-C).
"""
from __future__ import annotations

import argparse
import re
import statistics
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent
sys.path.insert(0, str(REPO.parent / "tools" / "dmm"))
sys.path.insert(0, str(REPO.parent / "tools" / "load"))
from dl3021 import Dl3021  # noqa: E402
from dmm6500 import Dmm6500  # noqa: E402

TUI = REPO / "build_tui" / "psu302_tui"
BENCH = REPO.parent / "Kvasir_SDK" / "tools" / "kvasir_bench.py"
STATUS = re.compile(
    r"^status out=(\d) cc=(\d) cv=(\d) uV=(-?\d+) uA=(-?\d+) .*heatsink=(-?\d+) .*faults=(0x[0-9a-f]+)")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--volts", type=float, default=10.0)
    ap.add_argument("--amps", type=float, default=0.5)
    ap.add_argument("--minutes", type=float, default=60)
    ap.add_argument("--interval", type=float, default=10)
    ap.add_argument("--max-heatsink", type=int, default=70)
    ap.add_argument("--csv")
    a = ap.parse_args()
    seconds = a.minutes * 60
    log = Path(a.csv).with_suffix(".tui.log") if a.csv else Path("/dev/null")
    rows: list[tuple[float, float, int]] = []
    tui = subprocess.Popen([str(TUI), "--dump", f"set={a.volts:g},{a.amps + 0.3:.2f}", "on",
                            f"seconds={seconds + 30:g}"], stdout=open(log, "w"), stderr=subprocess.STDOUT)
    stop = ""
    try:
        with Dmm6500(timeout=30) as dmm, Dl3021() as load:
            dmm.configure("dcv", range_=100 if a.volts > 10 else 10)
            dmm.checked(":SENS:VOLT:DC:NPLC 10")
            time.sleep(3)
            load.checked(":SOUR:TRAN 0")
            load.set("cc", a.amps)
            load.on()
            t0 = time.monotonic()
            while time.monotonic() - t0 < seconds:
                v = dmm.read()[0]
                last = [m for m in (STATUS.match(x) for x in log.read_text().splitlines()) if m][-1:] \
                    if a.csv else []
                hs = int(last[0][6]) if last else -1
                rows.append((time.monotonic() - t0, v, hs))
                if len(rows) % 30 == 1:
                    print(
                        f"{rows[-1][0] / 60:5.1f} min  {v:.6f} V  heatsink {hs} degC", flush=True)
                if last and (last[0][1] != "1" or last[0][7] != "0x00"):
                    stop = f"board: out={last[0][1]} faults={last[0][7]}"
                    break
                if hs > a.max_heatsink:
                    stop = f"heatsink {hs} degC"
                    break
                if tui.poll() is not None:
                    stop = "the tui session ended early"
                    break
                time.sleep(max(0.0, a.interval - 2.0))
    finally:
        try:
            with Dl3021() as load:
                load.off()
        except Exception as e:  # noqa: BLE001
            print(f"!! could not switch the load off: {e}", file=sys.stderr)
        tui.terminate()
        tui.wait(timeout=10)
        subprocess.run([str(TUI), "--dump", "off", "seconds=1"],
                       capture_output=True, timeout=30)
    vs = [r[1] for r in rows]
    reps = [m for m in (STATUS.match(x)
                        for x in log.read_text().splitlines()) if m] if a.csv else []
    on = [m for m in reps if m[1] == "1"]
    print(f"{len(rows)} DMM readings (sign as the leads give it) over {rows[-1][0] / 60:.1f} min: mean {statistics.fmean(vs):.6f} V, spread "
          f"{1e3 * (max(vs) - min(vs)):.3f} mV, first-to-last {1e3 * (vs[-1] - vs[0]):+.3f} mV, stdev "
          f"{1e6 * statistics.pstdev(vs):.1f} uV; heatsink {rows[0][2]} -> {rows[-1][2]} (max "
          f"{max(r[2] for r in rows)}) degC")
    if reps:
        print(f"board: {len(reps)} reports, {len(on)} with the output on, CV in {sum(m[3] == '1' for m in on)}, "
              f"faults seen {sorted({m[7] for m in reps})}")
    if a.csv:
        with open(a.csv, "w") as f:
            f.write("seconds,volts_dmm,heatsink_degC\n")
            f.writelines(f"{r[0]:.1f},{r[1]:.7f},{r[2]}\n" for r in rows)
    ub = subprocess.run([sys.executable, "-B", str(BENCH), "ub", str(REPO / "build"), "psu302_sanitize"],
                        capture_output=True, text=True)
    print(f"ub: exit {ub.returncode} {ub.stdout.strip()[-200:]}")
    if stop:
        print(f"STOPPED EARLY: {stop}")
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
