# SPDX-License-Identifier: GPL-2.0-or-later
"""Shared helpers for the native test suites of the terminal programs (vi, htop, fetch, sysbench).

The programs build with the host cc (everything OS-specific is behind #ifdef __wasm__), run in a
real pseudo-terminal, and are checked through:
  Screen  a minimal xterm interpreter for the sequences our programs emit (it records malformed or
          unknown sequences in .errors and characters that auto-wrapped in .wraps)
  Pty     runs a program in a pty of a given size and collects every byte it writes
  render  optional PNG of a Screen, only if Python's PIL is installed (pictures for a human)
  Suite   command line (--build=B, -k NAME), native build, check counting, exit status

Standard library only. Linux or another system with pty and termios.
"""
import os, pty, re, select, struct, fcntl, termios, time, signal, subprocess, sys, shutil

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
DEF_FG, DEF_BG = (0xeb, 0xdb, 0xb2), (0x28, 0x28, 0x28)
SKIP = 77  # exit status of a suite that could not run at all (tools/test-all.sh prints SKIPPED)


class Cell:
    __slots__ = ("ch", "fg", "bg", "bold")

    def __init__(self, ch=" ", fg=None, bg=None, bold=False):
        self.ch, self.fg, self.bg, self.bold = ch, fg, bg, bold


class Screen:
    def __init__(self, rows, cols):
        self.rows, self.cols = rows, cols
        self.main = self._blank()
        self.alt = self._blank()
        self.grid = self.main
        self.r = self.c = 0
        self.fg = self.bg = None
        self.bold = False
        self.cursor_visible = True
        self.in_alt = False
        self.errors = []  # malformed or unknown sequences
        self.pending = b""
        self.saved = (0, 0)
        self.saved_main = (0, 0)
        self.wraps = 0  # characters that auto-wrapped onto the next line

    def _blank(self):
        return [[Cell() for _ in range(self.cols)] for _ in range(self.rows)]

    def scroll(self):
        self.grid.pop(0)
        self.grid.append([Cell() for _ in range(self.cols)])

    def put(self, ch):
        if self.c >= self.cols:
            self.wraps += 1
            self.c = 0
            self.r += 1
            if self.r >= self.rows:
                self.r = self.rows - 1
                self.scroll()
        self.grid[self.r][self.c] = Cell(ch, self.fg, self.bg, self.bold)
        self.c += 1

    def sgr(self, params):
        p = [int(x) if x else 0 for x in params.split(";")] if params else [0]
        i = 0
        while i < len(p):
            v = p[i]
            if v == 0:
                self.fg = self.bg = None; self.bold = False
            elif v == 1:
                self.bold = True
            elif v == 22:
                self.bold = False
            elif v in (3, 23, 4, 24, 7, 27):
                pass
            elif v == 39:
                self.fg = None
            elif v == 49:
                self.bg = None
            elif v in (38, 48):
                if i + 4 < len(p) and p[i + 1] == 2:
                    col = (p[i + 2], p[i + 3], p[i + 4])
                    if any(x > 255 for x in col):
                        self.errors.append("bad rgb %r" % (col,))
                    if v == 38: self.fg = col
                    else: self.bg = col
                    i += 4
                elif i + 2 < len(p) and p[i + 1] == 5:
                    i += 2
                else:
                    self.errors.append("bad extended colour %r" % params)
                    return
            elif 30 <= v <= 37 or 40 <= v <= 47 or 90 <= v <= 97 or 100 <= v <= 107:
                pass
            else:
                self.errors.append("unknown SGR %d" % v)
            i += 1

    def csi(self, priv, params, final):
        nums = [int(x) if x else 0 for x in params.split(";")] if params else []
        n = nums[0] if nums and nums[0] else 1
        if priv == "?":
            if params == "1049":
                if final == "h" and not self.in_alt:
                    self.in_alt = True; self.alt = self._blank(); self.grid = self.alt; self.saved_main = (self.r, self.c)
                elif final == "l" and self.in_alt:
                    self.in_alt = False; self.grid = self.main; self.r, self.c = self.saved_main
            elif params == "25":
                self.cursor_visible = final == "h"
            elif params in ("1", "7", "2004", "1000", "1006"):
                pass
            else:
                self.errors.append("unknown private mode %s%s" % (params, final))
            return
        if final == "m":
            self.sgr(params)
        elif final in "Hf":
            r = (nums[0] if len(nums) > 0 and nums[0] else 1) - 1
            c = (nums[1] if len(nums) > 1 and nums[1] else 1) - 1
            self.r, self.c = max(0, min(self.rows - 1, r)), max(0, min(self.cols - 1, c))
        elif final == "A":
            self.r = max(0, self.r - n)
        elif final == "B":
            self.r = min(self.rows - 1, self.r + n)
        elif final == "C":
            self.c = min(self.cols - 1, self.c + n)
        elif final == "D":
            self.c = max(0, self.c - n)
        elif final == "G":
            self.c = max(0, min(self.cols - 1, n - 1))
        elif final == "J":
            self.c = min(self.c, self.cols - 1)  # xterm: a pending wrap leaves the cursor in the last column
            m = nums[0] if nums else 0
            rows = range(self.rows) if m in (2, 3) else range(self.r + 1, self.rows) if m == 0 else range(0, self.r)
            for rr in rows:
                self.grid[rr] = [Cell(" ", None, self.bg) for _ in range(self.cols)]
            if m == 0:
                for cc in range(self.c, self.cols): self.grid[self.r][cc] = Cell(" ", None, self.bg)
            if m == 1:
                for cc in range(0, self.c + 1): self.grid[self.r][cc] = Cell(" ", None, self.bg)
        elif final == "K":
            self.c = min(self.c, self.cols - 1)
            m = nums[0] if nums else 0
            rng = range(self.c, self.cols) if m == 0 else range(0, self.c + 1) if m == 1 else range(self.cols)
            for cc in rng:
                if cc < self.cols: self.grid[self.r][cc] = Cell(" ", None, self.bg)
        else:
            self.errors.append("unknown CSI %s%s" % (params, final))

    def feed(self, data: bytes):
        data = self.pending + data
        self.pending = b""
        i = 0
        while i < len(data):
            b = data[i]
            if b == 0x1b:
                if i + 1 >= len(data):
                    self.pending = data[i:]; return
                nb = data[i + 1]
                if nb == ord("["):
                    m = re.compile(rb"\x1b\[([?]?)([0-9;]*)([\x40-\x7e])").match(data, i)
                    if not m:
                        if len(data) - i < 32 and re.fullmatch(rb"\x1b\[[?]?[0-9;]*", data[i:]):
                            self.pending = data[i:]; return
                        self.errors.append("malformed CSI %r" % data[i:i + 12]); i += 2; continue
                    self.csi(m.group(1).decode(), m.group(2).decode(), m.group(3).decode())
                    i = m.end(); continue
                if nb == ord("7"):
                    self.saved = (self.r, self.c); i += 2; continue
                if nb == ord("8"):
                    self.r, self.c = self.saved; i += 2; continue
                self.errors.append("unknown ESC %r" % data[i:i + 4]); i += 2; continue
            if b == 0x0d:
                self.c = 0; i += 1; continue
            if b == 0x0a:
                self.r += 1
                if self.r >= self.rows: self.r = self.rows - 1; self.scroll()
                i += 1; continue
            if b == 0x08:
                self.c = max(0, self.c - 1); i += 1; continue
            if b == 0x07:
                i += 1; continue
            if b == 0x09:
                self.c = min(self.cols - 1, (self.c // 8 + 1) * 8); i += 1; continue
            if b < 0x20:
                self.errors.append("control byte %d" % b); i += 1; continue
            l = 1 if b < 0x80 else 2 if b < 0xe0 else 3 if b < 0xf0 else 4
            if i + l > len(data):
                self.pending = data[i:]; return
            try:
                ch = data[i:i + l].decode("utf-8")
            except UnicodeDecodeError:
                self.errors.append("bad utf-8 %r" % data[i:i + l]); ch = "?"
            self.put(ch)
            i += l

    def text(self, r):
        return "".join(c.ch for c in self.grid[r])

    def dump(self):
        return "\n".join(self.text(r).rstrip() for r in range(self.rows))


def render(screen, path, cell_w=10, cell_h=20, fg=DEF_FG, bg=DEF_BG):
    """Write a PNG of the screen if PIL is installed; otherwise do nothing. For a human to look at."""
    try:
        from PIL import Image, ImageDraw, ImageFont
    except ImportError:
        return False
    fonts = os.path.join(ROOT, "rootfs", "usr", "share", "fonts")
    font = ImageFont.truetype(os.path.join(fonts, "JetBrainsMonoNerdFontMono-Regular.ttf"), 16)
    bfont = ImageFont.truetype(os.path.join(fonts, "JetBrainsMonoNerdFontMono-Bold.ttf"), 16)
    img = Image.new("RGB", (screen.cols * cell_w, screen.rows * cell_h), bg)
    d = ImageDraw.Draw(img)
    for r in range(screen.rows):
        for c in range(screen.cols):
            cell = screen.grid[r][c]
            x, y = c * cell_w, r * cell_h
            cb = cell.bg or bg
            cf = cell.fg or fg
            d.rectangle([x, y, x + cell_w - 1, y + cell_h - 1], fill=cb)
            ch = cell.ch
            if ch == "▀":
                d.rectangle([x, y, x + cell_w - 1, y + cell_h // 2 - 1], fill=cf)
            elif ch == "▄":
                d.rectangle([x, y + cell_h // 2, x + cell_w - 1, y + cell_h - 1], fill=cf)
            elif ch == "█":
                d.rectangle([x, y, x + cell_w - 1, y + cell_h - 1], fill=cf)
            elif ch != " ":
                d.text((x, y + 1), ch, font=bfont if cell.bold else font, fill=cf)
    img.save(path)
    return True


class Pty:
    """Run argv in a pseudo-terminal of the given size; collect every output byte."""

    def __init__(self, argv, rows=24, cols=80, env=None, cwd=None):
        self.rows, self.cols = rows, cols
        pid, fd = pty.fork()
        if pid == 0:
            try:
                if cwd: os.chdir(cwd)
                e = dict(os.environ)
                e.update({"TERM": "xterm-256color"})
                if env: e.update(env)
                os.execvpe(argv[0], argv, e)
            finally:
                os._exit(127)
        self.pid, self.fd = pid, fd
        fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
        self.out = b""
        self.status = None
        self.eof = False

    def pump(self, t=0.05):
        """Collect output for t seconds (less if the program closes the terminal)."""
        end = time.time() + t
        while not self.eof:
            left = end - time.time()
            if left <= 0: break
            r, _, _ = select.select([self.fd], [], [], left)
            if not r: continue
            try:
                d = os.read(self.fd, 65536)
            except OSError:
                self.eof = True; break
            if not d: self.eof = True; break
            self.out += d

    def until(self, pred, timeout=10.0, step=0.02):
        """Collect output until pred(self) is true or timeout seconds pass. Returns pred's last value."""
        end = time.time() + timeout
        while True:
            v = pred(self)
            if v or time.time() >= end or self.eof:
                return v or pred(self)
            self.pump(step)

    def settle(self, quiet=0.15, timeout=5.0):
        """Collect output until the program has been silent for `quiet` seconds (at most timeout)."""
        end = time.time() + timeout
        last, n = time.time(), len(self.out)
        while time.time() < end and not self.eof:
            self.pump(0.02)
            if len(self.out) != n: last, n = time.time(), len(self.out)
            elif time.time() - last >= quiet: break

    def answered(self, before, timeout=5.0, quiet=0.15):
        """After keys: wait until output grows past `before` bytes, then until it stops."""
        self.until(lambda p: len(p.out) > before, timeout)
        self.settle(quiet)

    def sees(self, pred, timeout=10.0):
        """Collect output until pred(screen) is true or timeout seconds pass; returns the screen."""
        self.until(lambda p: pred(p.screen()), timeout, step=0.05)
        return self.screen()

    def ready(self, marker=b"\x1b[?1049h", timeout=15.0):
        """Wait until the program has started drawing (by default: entered the alternate screen)."""
        ok = self.until(lambda p: marker in p.out, timeout)
        self.settle()
        return ok

    def send(self, s, delay=0.03):
        if isinstance(s, str): s = s.encode()
        os.write(self.fd, s)
        self.pump(delay)

    def keys(self, seq, delay=0.02):
        """seq: list of strings; each is written then we pause (so Escape stands alone)."""
        for k in seq:
            self.send(k, 0.06 if k == "\x1b" else delay)

    def wait(self, timeout=20):
        """Wait for the program to exit; returns its wait status, or None (and kills it) on timeout."""
        end = time.time() + timeout
        while time.time() < end:
            self.pump(0.05)
            p, st = os.waitpid(self.pid, os.WNOHANG)
            if p:
                self.pump(0.05)
                self.status = st
                self._close()
                return st
        self.kill()
        return None

    def kill(self):
        try:
            os.kill(self.pid, signal.SIGKILL)
            os.waitpid(self.pid, 0)
        except (ProcessLookupError, ChildProcessError):
            pass
        self._close()

    def _close(self):
        try:
            os.close(self.fd)
        except OSError:
            pass
        self.eof = True

    def screen(self):
        s = Screen(self.rows, self.cols)
        s.feed(self.out)
        return s


class Suite:
    """Command line, native build and check counting shared by the suites.

    Usage in a test file:
        T = Suite("htop")             # parses --build=B (default: build) and -k NAME
        exe = T.build("htop", ["bin/htop/htop.c"])
        T.check("name", condition)
        T.finish()                    # prints "htop: N passed, M failed" and exits 1 on failure
    """

    def __init__(self, name):
        self.name = name
        args = sys.argv[1:]
        build = "build"
        self.only = None
        i = 0
        while i < len(args):
            a = args[i]
            if a.startswith("--build="): build = a[8:]
            elif a == "-k" and i + 1 < len(args): self.only = args[i + 1]; i += 1
            elif a in ("-h", "--help"):
                print((sys.modules["__main__"].__doc__ or "").strip()); sys.exit(0)
            else:
                print("unknown argument: " + a, file=sys.stderr); sys.exit(2)
            i += 1
        self.build_dir = build if os.path.isabs(build) else os.path.join(ROOT, build)
        self.bin = os.path.join(self.build_dir, "native", "bin")
        self.out = os.path.join(self.build_dir, "native", name)  # scratch files and PNG renders
        self.home = os.path.join(self.out, "home")                # $HOME for the programs: never the real one
        os.makedirs(self.bin, exist_ok=True)
        os.makedirs(os.path.join(self.home, ".config", "ucos"), exist_ok=True)
        self.set_theme("deck")
        self.ok = self.fails = 0
        self.notes = []
        cc = os.environ.get("CC", "cc")
        if not shutil.which(cc):
            self.skip("no C compiler (%s) found" % cc)
        self.cc = cc

    def skip(self, why):
        print("%s: SKIPPED: %s" % (self.name, why))
        sys.exit(SKIP)

    def set_theme(self, name):
        with open(os.path.join(self.home, ".config", "ucos", "theme"), "w") as f:
            f.write(name + "\n")

    def env(self, **kw):
        """Environment for a program under test: private HOME, plus the given variables."""
        e = {"HOME": self.home}
        e.update(kw)
        return e

    def build(self, exe, sources, extra=()):
        """Compile sources (paths relative to the repository) with the host cc into B/native/bin/exe."""
        path = os.path.join(self.bin, exe)
        cmd = [self.cc, "-O2", "-Wall", "-o", path] + [os.path.join(ROOT, s) for s in sources] + list(extra)
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode != 0:
            print(r.stdout + r.stderr)
            print("%s: build failed: %s" % (self.name, " ".join(cmd)))
            sys.exit(1)
        return path

    def check(self, name, cond, detail=""):
        if cond:
            self.ok += 1; print("  ok    " + name)
        else:
            self.fails += 1; print("  FAIL  " + name + ("  (" + detail + ")" if detail else ""))
        return bool(cond)

    def note(self, s):
        self.notes.append(s)

    def finish(self):
        extra = "".join("; " + n for n in self.notes)
        print("%s: %d checks, %d passed, %d failed%s" % (self.name, self.ok + self.fails, self.ok, self.fails, extra))
        sys.exit(1 if self.fails or self.ok == 0 else 0)
