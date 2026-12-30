# SPDX-License-Identifier: GPL-2.0-or-later
"""Native test suite for fetch: built with the host cc, run in a pseudo-terminal.

  python3 bin/fetch/tests/test_fetch.py [--build=B]

Checks every logo in both themes, the animation (frames keep coming, about 30 per second, the
screen is never cleared, a key ends it), plain text when stdout is a pipe, widths from 20 to 130
columns, and that the theme file wins over $THEME and is followed live by fetch -a.
Scratch files go to B/native/fetch/ (B defaults to build). Exits 1 if a check fails.
"""
import os, re, subprocess, sys, time
sys.dont_write_bytecode = True  # no __pycache__ in tools/
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "tools"))
from vt import ROOT, Pty, Suite, render  # noqa: E402

T = Suite("fetch")
FETCH = T.build("fetch", ["bin/fetch/fetch.c"])
LOGO = os.path.join(ROOT, "rootfs", "usr", "share", "fetch", "logo.txt")
check = T.check
FIELDS = ["OS", "Kernel", "Uptime", "Shell", "Terminal", "Theme", "Font", "Memory", "Processes", "Syscall"]
ORANGE = {"deck": b"254;128;25", "brand": b"254;119;0"}

for theme in ["deck", "brand"]:
    T.set_theme(theme)  # the theme file wins over $THEME, so both say the same
    for logo in ["mark", "cube", "torus", "text"]:
        p = Pty([FETCH, "--logo", logo], 30, 110, env=T.env(THEME=theme, USER="clubs", FETCH_LOGO=LOGO))
        st = p.wait()
        sc = p.screen(); txt = sc.dump()
        check(f"static {theme}/{logo}: exit 0", st == 0)
        check(f"static {theme}/{logo}: all fields", all(re.search(r"\b%s\b" % f, txt) for f in FIELDS) and "clubs@" in txt)
        check(f"static {theme}/{logo}: escapes well formed", not sc.errors, repr(sc.errors[:3]))
        if logo != "text":
            check(f"static {theme}/{logo}: half blocks drawn", txt.count("▀") + txt.count("▄") > 50)
        check(f"static {theme}/{logo}: theme orange used", ORANGE[theme] in p.out)

# animation
T.set_theme("deck")
for logo in ["mark", "torus", "cube"]:
    t_start = time.time()
    p = Pty([FETCH, "-a", "--logo", logo], 30, 110, env=T.env(USER="clubs", FETCH_STATS="1"))
    p.pump(0.4); first = len(p.out)
    sc0 = p.screen(); render(sc0, os.path.join(T.out, f"anim_{logo}_a.png"))
    p.pump(1.6)
    sc1 = p.screen(); render(sc1, os.path.join(T.out, f"anim_{logo}_b.png"))
    grew = len(p.out) - first
    elapsed = time.time() - t_start  # about 2 s, longer when this machine is busy
    p.send("x", 0.1); st = p.wait(10)
    out = p.out
    check(f"anim {logo}: exits on a key", st == 0)
    check(f"anim {logo}: hides then shows cursor", b"\x1b[?25l" in out and out.rfind(b"\x1b[?25h") > out.rfind(b"\x1b[?25l"))
    check(f"anim {logo}: never clears the screen", b"\x1b[2J" not in out and b"\x1b[J" not in out)
    check(f"anim {logo}: frames keep coming", grew > 10000, f"{grew} bytes")
    check(f"anim {logo}: logo changed between frames", [sc0.text(r) for r in range(30)] != [sc1.text(r) for r in range(30)] or any(sc0.grid[r][c].fg != sc1.grid[r][c].fg for r in range(30) for c in range(48)))
    check(f"anim {logo}: escapes well formed", not sc1.errors and not p.screen().errors)
    check(f"anim {logo}: info intact after animation", all(f in p.screen().dump() for f in FIELDS))
    m = re.search(rb"fetch: (\d+) frames, ([0-9.]+) ms per frame", out)
    fps = int(m.group(1)) / elapsed if m else 0
    if m: print(f"    {logo}: {m.group(1).decode()} frames in {elapsed:.2f} s ({fps:.1f} per second), {m.group(2).decode()} ms per frame")
    # The frame count depends on how long this script let it run, so divide by the measured time
    # (the bounds are the old 45 to 75 frames in 2 s).
    check(f"anim {logo}: about 30 fps", m and 22.5 <= fps <= 37.5, f"{fps:.1f} fps: " + (m.group(0).decode() if m else "no stats line"))

# not a terminal
env = {"USER": "clubs", "PATH": "/usr/bin:/bin", "HOME": T.home}
r = subprocess.run([FETCH], capture_output=True, env=env, timeout=20)
t = r.stdout.decode()
check("pipe: plain text, no escapes", r.returncode == 0 and "\x1b" not in t and all(f in t for f in FIELDS))
r = subprocess.run([FETCH, "-a"], capture_output=True, stdin=subprocess.DEVNULL, timeout=20, env=env)
check("pipe: -a falls back to text and exits", r.returncode == 0 and "\x1b" not in r.stdout.decode())

# every width from 20 to 130: no wrapping, an ellipsis instead of a cut, fields present
for w in [20, 24, 30, 40, 45, 50, 57, 60, 70, 74, 79, 80, 90, 100, 130]:
    p = Pty([FETCH], 60, w, env=T.env(USER="clubs")); p.wait()
    sc = p.screen()
    check(f"{w} cols: nothing wraps", sc.wraps == 0 and not sc.errors)
    t = sc.dump()
    check(f"{w} cols: fields present", all(k in t for k in ["OS", "Kernel", "Memory", "Syscall"]))
    check(f"{w} cols: memory line format", re.search(r"Memory +[0-9.]+ (MiB used of|GiB used of|[A-Za-z ]*…)", t) is not None)

# the theme file wins over $THEME and is followed live
T.set_theme("brand")
p = Pty([FETCH], 40, 100, env=T.env(THEME="deck", USER="u")); p.wait()
check("theme: the theme file (brand) wins over THEME=deck", "brand (42 brand)" in p.screen().dump())
T.set_theme("deck")
p = Pty([FETCH, "-a"], 40, 100, env=T.env(USER="u")); p.sees(lambda sc: "deck" in sc.dump())
T.set_theme("brand")  # fetch -a re-reads the theme file about once a second
sc = p.sees(lambda sc: "brand (42 brand)" in sc.dump(), 6)
check("theme: fetch -a follows a live theme switch (within 6 s)", "brand (42 brand)" in sc.dump() and b"254;119;0" in p.out[-30000:])
p.send("q"); p.wait()
T.finish()
