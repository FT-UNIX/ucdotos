# SPDX-License-Identifier: GPL-2.0-or-later
"""Native test suite for sysbench (the program is bin/sysbench.c; its tests live here because a
single-file program has no directory of its own, and a bin/sysbench/ directory would make the
build treat it as a second program of the same name).

  python3 bin/fetch/tests/test_sysbench.py [--build=B]

Runs sysbench in pseudo-terminals of 110, 80, 60 and 45 columns with a simulated 100 us clock:
nothing wraps, columns are dropped from the right as the terminal narrows, and the clock
resolution is reported. Exits 1 if a check fails.
"""
import os, re, sys
sys.dont_write_bytecode = True  # no __pycache__ in tools/
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "tools"))
from vt import Pty, Suite  # noqa: E402

T = Suite("sysbench")
SYSBENCH = T.build("sysbench", ["bin/sysbench.c"], ["-lm"])
check = T.check

for w, want, drop in [(110, ["first", "vs linux", "linux", "unkernel", "qemu"], []),
                      (80, ["first", "vs linux", "linux"], ["qemu", "unkernel"]),
                      (60, ["first", "vs linux"], ["qemu", "linux"]),
                      (45, ["best batch"], ["first", "vs linux", "linux"])]:
    p = Pty([SYSBENCH, "--clock-res", "100"], 40, w, env=T.env()); st = p.wait(60)
    sc = p.screen(); t = sc.dump()
    hdr = [l for l in t.splitlines() if "best batch" in l and "call" in l]
    check(f"{w} cols: exits 0", st == 0, f"status {st}")
    check(f"{w} cols: nothing wraps", sc.wraps == 0)
    check(f"{w} cols: columns {want} kept, {drop} dropped", hdr and all(x in hdr[0] for x in want) and not any(re.search(r"\b%s\b" % d, hdr[0].split("vs linux")[-1]) for d in drop), hdr[0] if hdr else "no header")
    check(f"{w} cols: resolution in header", "clock resolution 100.0 us" in " ".join(t.split()))
T.finish()
