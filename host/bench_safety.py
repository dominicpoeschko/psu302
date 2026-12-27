#!/usr/bin/env python3
"""Link loss, repeated (plan A6): the output must switch off 5 s after the last host message, every time.

    python3 -B host/bench_safety.py [--repeat 20] [--volts 5] [--load-amps 0.3]

Per cycle: one psu302_tui session switches the output on (load CC --load-amps on X2) and ends; then silence for
--silence s; then a session that only listens must see the output off with linkLost (0x08) latched in the faults,
and the board's log must have said "link lost" once more. The latch clears at the next SetEnabled (the next
cycle's `on`). Stops at the first cycle that misses. Load and output off at the end; the sanitizer count after.
"""
from __future__ import annotations

import argparse
import re
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent
sys.path.insert(0, str(REPO.parent / "tools" / "load"))
from dl3021 import Dl3021  # noqa: E402

TUI = REPO / "build_tui" / "psu302_tui"
BENCH = REPO.parent / "Kvasir_SDK" / "tools" / "kvasir_bench.py"
LOGDIR = REPO / "build" / "rtt_log" / "psu302_sanitize"
STATUS = re.compile(r"^status out=(\d) .*uA=(-?\d+) .*faults=(0x[0-9a-f]+)")


def tui(*args: str, seconds: float) -> list[re.Match]:
    out = subprocess.run([str(TUI), "--dump", *args, f"seconds={seconds:g}"], capture_output=True, text=True,
                         timeout=seconds + 30).stdout
    return [m for m in (STATUS.match(x) for x in out.splitlines()) if m]


def link_lost_lines() -> int:
    log = max(LOGDIR.glob("*.rttlog"), key=lambda p: p.stat().st_mtime)
    return sum("link lost" in line for line in log.read_text(errors="replace").splitlines())


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--repeat", type=int, default=20)
    ap.add_argument("--volts", type=float, default=5.0)
    ap.add_argument("--load-amps", type=float, default=0.3)
    ap.add_argument("--silence", type=float, default=7.0)
    a = ap.parse_args()
    failed = ""
    try:
        with Dl3021() as load:
            load.checked(":SOUR:TRAN 0")
            load.set("cc", a.load_amps)
            load.on()
            for n in range(1, a.repeat + 1):
                before = link_lost_lines()
                on = tui(
                    f"set={a.volts:g},{a.load_amps + 0.3:.2f}", "on", seconds=1.5)
                t_end = time.monotonic()
                if not any(m[1] == "1" for m in on):
                    failed = f"cycle {n}: the output did not report on"
                    break
                loaded = max(int(m[2]) for m in on) / 1e3
                time.sleep(a.silence)
                after = tui(seconds=1.5)
                lines = link_lost_lines() - before
                ok = after and all(m[1] == "0" for m in after) and int(
                    after[-1][3], 16) & 0x08 and lines == 1
                print(f"{n:2d}: on ({loaded:.0f} mA), silent {time.monotonic() - t_end:.1f} s -> out="
                      f"{after[-1][1] if after else '?'} faults={after[-1][3] if after else '?'}, "
                      f"'link lost' lines +{lines}  {'ok' if ok else 'FAIL'}", flush=True)
                if not ok:
                    failed = f"cycle {n}"
                    break
    finally:
        try:
            with Dl3021() as load:
                load.off()
        except Exception as e:  # noqa: BLE001
            print(f"!! could not switch the load off: {e}", file=sys.stderr)
        tui("off", seconds=1)
    ub = subprocess.run([sys.executable, "-B", str(BENCH), "ub", str(REPO / "build"), "psu302_sanitize"],
                        capture_output=True, text=True)
    print(f"ub: exit {ub.returncode} {ub.stdout.strip()[-200:]}")
    if failed:
        print(f"FAILED: {failed}")
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
