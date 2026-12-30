# SPDX-License-Identifier: GPL-2.0-or-later
"""Native test suite for htop: built with the host cc, run in a pseudo-terminal. On Linux the
native build reads /proc, so it lists the host's processes.

  python3 bin/htop/tests/test_htop.py [--build=B]

Checks the meters and columns in both themes, sorting, help, selection, the kill flow (on a
helper process, bin/htop/tests/victim42.c), the plain table when stdout is a pipe, widths from
30 to 130 columns, and that the theme file wins over $THEME and is followed live.
Scratch files go to B/native/htop/ (B defaults to build). Exits 1 if a check fails.
"""
import os, subprocess, sys, time
sys.dont_write_bytecode = True  # no __pycache__ in tools/
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "tools"))
from vt import Pty, Suite, render  # noqa: E402

T = Suite("htop")
if not os.path.isdir("/proc/self"):
    T.skip("the native htop reads /proc, which this system does not have")
HTOP = T.build("htop", ["bin/htop/htop.c"])
VICTIM = T.build("victim42", ["bin/htop/tests/victim42.c"])
check = T.check
ORANGE = {"deck": (254, 128, 25), "brand": (254, 119, 0)}
BLUE = {"deck": (0x83, 0xa5, 0x98), "brand": (0xad, 0xc7, 0x87)}

for theme in ["deck", "brand"]:
    T.set_theme(theme)  # the theme file wins over $THEME, so both say the same
    p = Pty([HTOP], 30, 110, env=T.env(THEME=theme))
    p.ready(); sc = p.sees(lambda sc: "Command" in sc.dump() and "F10" in sc.dump()); t = sc.dump()
    check(f"{theme}: alternate screen + hidden cursor", b"\x1b[?1049h" in p.out and b"\x1b[?25l" in p.out)
    for f in ["CPU", "Mem", "Heap", "Sys", "Tasks:", "Uptime:", "Syscalls/s:", "PID", "PPID", "CPU%", "MEM", "SYSC/s", "TIME+", "ACTIVITY", "Command", "F10", "Quit", "F9", "Kill"]:
        check(f"{theme}: shows {f}", f in t)
    check(f"{theme}: escapes well formed", not sc.errors, repr(sc.errors[:3]))
    o = ORANGE[theme]
    check(f"{theme}: theme colours", ("%d;%d;%d" % o).encode() in p.out)

    def sorted_col(sc):
        r = 5
        cols = [c for c in range(sc.cols) if sc.grid[r][c].bg == o]
        return "".join(sc.grid[r][c].ch for c in cols).strip()

    def pids(sc):
        return [int(sc.text(r).split()[0]) for r in range(6, 29) if sc.text(r).strip()]

    check(f"{theme}: default sort CPU%", sorted_col(sc) == "CPU%", sorted_col(sc))
    p.send("M", 0); check(f"{theme}: M sorts by MEM", sorted_col(p.sees(lambda sc: sorted_col(sc) == "MEM")) == "MEM")
    p.send("N", 0); sc = p.sees(lambda sc: sorted_col(sc) == "PID"); check(f"{theme}: N sorts by PID", sorted_col(sc) == "PID")
    check(f"{theme}: PID order ascending", pids(sc) == sorted(pids(sc)))
    p.send("I", 0); sc = p.sees(lambda sc: len(pids(sc)) > 1 and pids(sc) == sorted(pids(sc), reverse=True))
    check(f"{theme}: I inverts", pids(sc) == sorted(pids(sc), reverse=True))
    p.send("\x1b[17~", 0); check(f"{theme}: F6 cycles sort column", sorted_col(p.sees(lambda sc: sorted_col(sc) == "PPID")) == "PPID")
    HELP = "kill the selected process"
    p.send("h", 0); check(f"{theme}: help box", HELP in p.sees(lambda sc: HELP in sc.dump()).dump())
    p.send(" ", 0); check(f"{theme}: help closes", HELP not in p.sees(lambda sc: HELP not in sc.dump()).dump())
    blue = BLUE[theme]

    def selrow(sc): return [r for r in range(6, 29) if sc.grid[r][3].bg == blue]

    def pid_at(sc, r): return sc.text(r).split()[0] if sc.text(r).strip() else None

    # The selection follows its process, and the host's processes come and go between two
    # refreshes, which can move rows. So the check is: three Downs select the process that was
    # three rows below. If the list changed under the keys (pid not where expected), go back and
    # try again, a few times.
    moved, info = False, ""
    for attempt in range(5):
        sc = p.screen(); s0 = selrow(sc)
        want = pid_at(sc, s0[0] + 3) if s0 and s0[0] + 3 < 29 else None
        p.keys(["\x1b[B"] * 3); p.pump(0.2)
        sc1 = p.screen(); s1 = selrow(sc1)
        got = pid_at(sc1, s1[0]) if s1 else None
        info += f" try {attempt + 1}: rows {s0} -> {s1}, pid {got}, wanted {want};"
        if want and got == want: moved = True; break
        p.keys(["\x1b[A"] * 3); p.pump(0.3)
    check(f"{theme}: arrows move the selection", moved, info)
    p.send("q"); st = p.wait()
    check(f"{theme}: q quits, leaves alt screen, shows cursor", st == 0 and p.out.rfind(b"\x1b[?1049l") > p.out.rfind(b"\x1b[?1049h") and b"\x1b[?25h" in p.out[-30:])
    render(p.screen(), os.path.join(T.out, f"htop_after_{theme}.png"))

# kill flow: sort by PID, find victim42, select it, k, then n (cancel), then F9 + y
T.set_theme("deck")
victim = subprocess.Popen([VICTIM, "1000"])
victim2 = subprocess.Popen([VICTIM, "1000"])
p = Pty([HTOP], 40, 110, env=T.env()); p.ready()
p.send("N", 0.3); p.send("I", 0.3); p.send("\x1b[H", 0.4)
sc = p.sees(lambda sc: any("victim42" in sc.text(r) for r in range(6, 39)))
rows = [r for r in range(6, 39) if "victim42" in sc.text(r)]
check("kill: victim visible", len(rows) >= 1)
if rows:
    target = int(sc.text(rows[0]).split()[0])
    blue = BLUE["deck"]
    for _ in range(12):  # host processes come and go: steer the selection onto the victim row
        sc = p.screen()
        sel = [r for r in range(6, 39) if sc.grid[r][3].bg == blue]
        vic = [r for r in range(6, 39) if "victim42" in sc.text(r) and int(sc.text(r).split()[0]) == target]
        if not sel or not vic or sel[0] == vic[0]: break
        p.keys(["\x1b[B" if vic[0] > sel[0] else "\x1b[A"] * abs(vic[0] - sel[0])); p.pump(0.2)
    p.send("k", 0); t = p.sees(lambda sc: "with SIGTERM?" in sc.dump()).dump()
    check("kill: confirmation shows pid and name", f"Kill {target} (victim42) with SIGTERM? [y/N]" in t)
    p.send("n", 0.3)
    check("kill: n cancels", (victim.poll() is None and victim2.poll() is None))
    p.sees(lambda sc: "with SIGTERM?" not in sc.dump(), 3)
    p.send("\x1b[20~", 0)
    check("kill: F9 asks again", "with SIGTERM?" in p.sees(lambda sc: "with SIGTERM?" in sc.dump()).dump())
    p.send("y", 0)
    end = time.time() + 10
    while time.time() < end and all(v.poll() is None for v in (victim, victim2)): p.pump(0.05)
    p.pump(0.3)  # the other one must stay alive
    dead = [v for v in (victim, victim2) if v.poll() is not None]
    check("kill: y terminated exactly the selected process", len(dead) == 1 and dead[0].pid == target and dead[0].returncode == -15)
    check("kill: status message", f"sent SIGTERM to {target}" in p.sees(lambda sc: f"sent SIGTERM to {target}" in sc.dump()).dump())
p.send("\x1b[21~"); check("F10 quits", p.wait() == 0)
for v in (victim, victim2):
    if v.poll() is None: v.kill(); v.wait()
r = subprocess.run([HTOP], capture_output=True, stdin=subprocess.DEVNULL, timeout=20, env=dict(os.environ, **T.env()))
t = r.stdout.decode()
check("pipe: plain snapshot table", r.returncode == 0 and "\x1b" not in t and "PID" in t and "Command" in t and "Tasks:" in t and len(t.splitlines()) > 5)

# widths: nothing wraps, the footer and the header stay whole
for w in [30, 40, 50, 60, 69, 70, 80, 110, 130]:
    p = Pty([HTOP], 30, w, env=T.env()); p.ready()
    sc = p.sees(lambda sc: sc.text(29).startswith("F1"))
    check(f"{w} cols: nothing wraps", sc.wraps == 0 and not sc.errors)
    check(f"{w} cols: footer starts with whole F1Help", sc.text(29).startswith("F1Help"), sc.text(29))
    check(f"{w} cols: header has PID, CPU% and Command", all(k in sc.text(5) + sc.text(6) for k in ["PID", "CPU%", "Command"]))
    p.send("q"); p.wait()

# the theme file wins over $THEME and is followed live
BRAND_BG, DECK_BG = (0x0e, 0x36, 0x2e), (0x28, 0x28, 0x28)
T.set_theme("deck")
p = Pty([HTOP], 30, 100, env=T.env(THEME="brand")); p.ready(); p.pump(0.3)
check("theme: the theme file (deck) wins over THEME=brand", p.screen().grid[25][50].bg == DECK_BG)
T.set_theme("brand")
check("theme: follows a live theme switch (within 5 s; it refreshes every second)", p.sees(lambda sc: sc.grid[25][50].bg == BRAND_BG, 5).grid[25][50].bg == BRAND_BG)
p.send("q"); p.wait()
T.finish()
