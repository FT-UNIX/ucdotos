# SPDX-License-Identifier: GPL-2.0-or-later
"""Native test suite for vi: built with the host cc, driven through a pseudo-terminal.

  python3 bin/vi/tests/test_vi.py [--build=B] [-k NAME]

Three parts:
  1. File scenarios: each one edits a file with scripted keys and compares the saved bytes with
     what real Vim (vim -u NONE) saves for the same keys. Without vim on PATH these are skipped,
     except the few that carry their own expected bytes.
  2. Screen checks: statusline, modes, line numbers, syntax colours, minimal redraw, messages.
  3. Narrow terminal and theme checks: soft wrap at 40 columns, the theme file wins over $THEME.
Scratch files go to B/native/vi/ (B defaults to build). Exits 1 if a check fails.
"""
import os, re, shutil, sys, time
sys.dont_write_bytecode = True  # no __pycache__ in tools/
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "tools"))
from vt import Pty, Suite, render  # noqa: E402

T = Suite("vi")
VI = T.build("vi", ["bin/vi/vi.c", "bin/vi/regex.c"])
VIM = shutil.which("vim")

KEYS = {"Esc": "\x1b", "CR": "\r", "BS": "\x7f", "Up": "\x1b[A", "Down": "\x1b[B", "Right": "\x1b[C", "Left": "\x1b[D",
        "Home": "\x1b[H", "End": "\x1b[F", "PgUp": "\x1b[5~", "PgDn": "\x1b[6~", "Del": "\x1b[3~", "Tab": "\t"}


def parse(keys):
    """'ihello<Esc>:wq<CR>' -> chunks to write; Escape and every escape sequence go alone."""
    out = []
    for tok in re.split(r"(<[A-Za-z-]+>)", keys):
        if not tok: continue
        m = re.fullmatch(r"<([A-Za-z-]+)>", tok)
        if m and (m.group(1) in KEYS or m.group(1).startswith("C-")):
            n = m.group(1)
            out.append(KEYS[n] if n in KEYS else chr(ord(n[2].lower()) - 96))
        else:
            out.extend(list(tok))
    chunks, cur = [], ""
    for k in out:
        if k.startswith("\x1b"):
            if cur: chunks.append(cur); cur = ""
            chunks.append(k)
        else:
            cur += k
    if cur: chunks.append(cur)
    return chunks


LINES100 = "".join("line %d\n" % i for i in range(1, 101))
CSRC = '#include <stdio.h>\n/* a comment\n   spanning lines */\nint main(void) {\n\tprintf("hi %d\\n", 42); // say hi\n\treturn 0;\n}\n'

# name, initial content (None = file does not exist), keys, [expected bytes; None = ask Vim]
SCEN = [
    ("insert-new-file", None, "ihello world<Esc>:wq<CR>"),
    ("I-A-a", "middle\n", "Iabc <Esc>Adef<Esc>0ax<Esc>:wq<CR>"),
    ("o-O", "one\ntwo\n", "oafter one<Esc>jObefore two<Esc>Gotail<Esc>:wq<CR>"),
    ("hjkl-x", "abcd\nefgh\nijkl\n", "jlxjlxkhx:wq<CR>"),
    ("arrows", "abcd\nefgh\nijkl\n", "<Down><Right><Right>x<Down><Left>x<Up><Up>x:wq<CR>"),
    ("w-b-e", "foo bar.baz qux\nnext line\n", "wxexbx2wx:wq<CR>"),
    ("W-B-E", "foo bar.baz qux\nnext line\n", "WxExWWBx:wq<CR>"),
    ("0-dollar-caret", "   indented line\n", "$x0x^x:wq<CR>"),
    ("gg-G", "a\nb\nc\nd\n", "Gddggdd:wq<CR>"),
    ("count-G-gg", "a\nb\nc\nd\ne\n", "3Gdd2ggdd:wq<CR>"),
    ("ctrl-d", LINES100, "<C-d>dd:wq<CR>"),
    ("ctrl-d-u", LINES100, "<C-d><C-d><C-u>dd:wq<CR>"),
    ("ctrl-f", LINES100, "<C-f>dd:wq<CR>"),
    ("ctrl-f-b", LINES100, "<C-f><C-f><C-b>dd:wq<CR>"),
    ("dd-count", "1\n2\n3\n4\n5\n", "j3dd:wq<CR>"),
    ("dd-past-end", "1\n2\n3\n", "j5dd:wq<CR>"),
    ("dw-d$-D", "alpha beta gamma\nsecond line here\nthird\n", "dwj$bd$jlD:wq<CR>"),
    ("dw-end-of-line", "one two\nthree\n", "wdw:wq<CR>"),
    ("dw-across-blank", "a   \n  b c\n", "$dw:wq<CR>"),
    ("yy-p-P", "first\nsecond\n", "yyjpkkP:wq<CR>"),
    ("yw-p-charwise", "hello world\n", "ywP$p:wq<CR>"),
    ("x-p-swap", "ab cd\n", "xp:wq<CR>"),
    ("J-join", "a\n   b\nc)\n  )\n", "JjJ:wq<CR>"),
    ("J-count", "a\nb\nc\nd\n", "3J:wq<CR>"),
    ("r-replace", "hello\n", "rjllrL3rx:wq<CR>"),
    ("undo-multi", "abc\n", "xxxuu:wq<CR>"),
    ("undo-redo", "abc\n", "xxxuuu<C-r><C-r>:wq<CR>"),
    ("undo-insert", "x\n", "ahello<Esc>aworld<Esc>u:wq<CR>"),
    ("undo-dd-count", "1\n2\n3\n4\n", "2ddjddu:wq<CR>"),
    ("dot-dw", "a b c d e\n", "dw..:wq<CR>"),
    ("dot-insert", "1\n2\n3\n", "A!<Esc>j.j.:wq<CR>"),
    ("dot-count", "abcdefgh\n", "2x3.:wq<CR>"),
    ("dot-o", "a\nb\n", "onew<Esc>j.:wq<CR>"),
    ("count-motion", "1\n2\n3\n4\n5\n6\n7\n", "5jx2kx:wq<CR>"),
    ("count-x", "abcdefgh\n", "3xl2x:wq<CR>"),
    ("count-insert", "\n", "3ihi <Esc>:wq<CR>"),
    ("search-n-N", "foo\nbar\nfoo bar\nbaz foo\n", "/foo<CR>xnx:wq<CR>"),
    ("search-N-back", "foo\nbar\nfoo bar\nbaz foo\n", "/bar<CR>Nx:wq<CR>"),
    ("search-question", "ab\ncd\nab\ncd\n", "G?ab<CR>x:wq<CR>"),
    ("search-wrap", "x1\nx2\nx3\n", "G/x<CR>x:wq<CR>"),
    ("search-regex", "a1 b22 c333\n", "/[0-9][0-9]*<CR>x$?b.<CR>x:wq<CR>"),
    ("d-search", "one two three four\n", "d/thr<CR>:wq<CR>"),
    ("q-bang-discards", "keep\n", "dd:q!<CR>"),
    ("q-refuses-then-wq", "keep\n", "dd:q<CR>:wq<CR>"),
    ("x-cmd", "abc\n", "x:x<CR>"),
    ("ZZ", "abc\n", "x$xZZ"),
    ("goto-line", "1\n2\n3\n4\n5\n", ":4<CR>dd:2<CR>dd:wq<CR>"),
    ("goto-dollar", "1\n2\n3\n", ":$<CR>dd:wq<CR>"),
    ("set-nu", "a\nb\n", ":set nu<CR>x:set nonu<CR>jx:wq<CR>"),
    ("subst-global", "a a a\nb a\na\n", ":%s/a/X/g<CR>:wq<CR>"),
    ("subst-first", "a a a\nb a\n", ":%s/a/X/<CR>:wq<CR>"),
    ("subst-line", "foo foo\nfoo\n", ":s/foo/bar/g<CR>:wq<CR>"),
    ("subst-range-amp", "1\n2\n3\n4\n", ":2,3s/.*/<&>/<CR>:wq<CR>"),
    ("subst-delims", "a/b/c\n", ":s#/#-#g<CR>:wq<CR>"),
    ("visual-d", "1\n2\n3\n4\n", "jVjd:wq<CR>"),
    ("visual-y-p", "1\n2\n3\n", "VjyGp:wq<CR>"),
    ("visual-indent", "a\nb\nc\n", "Vj>:wq<CR>"),
    ("visual-J", "a\nb\nc\n", "VjjJ:wq<CR>"),
    ("visual-c", "a\nb\nc\n", "jVjcnew<Esc>:wq<CR>"),
    ("visual-subst", "a\na\na\n", "jVj:s/a/b/<CR>:wq<CR>"),
    ("utf8-x", "héllo wörld\n", "lxwlx$x:wq<CR>"),
    ("utf8-insert", "ab\n", "ação€<Esc>x:wq<CR>"),
    ("utf8-w-e", "café crème brûlée\n", "wdeex:wq<CR>"),
    ("cw-cc-C", "one two three\nline two\nthird line\n", "cwONE<Esc>jccnew<Esc>jwCend<Esc>:wq<CR>"),
    ("cw-on-blank", "a   b\n", "lcwX<Esc>:wq<CR>"),
    ("indent", "a\nb\n", ">>j>>k<<:wq<CR>"),
    ("f-t", "a,b,c,d\n", "f,x;xt,x0T,x:wq<CR>"),
    ("percent", "f(a, (b), c) x\n", "%x0%x:wq<CR>"),
    ("dG-dgg", "1\n2\n3\n4\n5\n", "jjdGkdgg:wq<CR>"),
    ("dj-dk", "1\n2\n3\n4\n5\n", "jdjjdk:wq<CR>"),
    ("e-other-file", "first file\n", ":w<CR>:e other.txt<CR>inew content<Esc>:w<CR>:e t.txt<CR>x:wq<CR>", b"irst file\n"),
    ("e-bang-revert", "orig\n", "dd:e!<CR>x:wq<CR>"),
    ("backspace-insert", "abc\ndef\n", "jA12<BS>3<Esc>0i<BS><Esc>:wq<CR>"),
    ("insert-enter", "abcdef\n", "lllli<CR><Esc>:wq<CR>"),
    ("tilde", "Hello\n", "3~:wq<CR>"),
    ("ctrl-r-redo-after-dot", "a b c\n", "dw.uu<C-r>:wq<CR>"),
    ("star", "foo bar foo baz\n", "*x:wq<CR>"),
    ("X-s-S", "abcdef\nline\n", "$Xhs9<Esc>jSnew<Esc>:wq<CR>"),
    ("p-count", "ab\n", "yl3p:wq<CR>"),
    ("dd-p-last", "a\nb\nc\n", "Gddggp:wq<CR>"),
    ("empty-buffer-write", "x\n", "dd:wq<CR>"),
    ("tab-display-move", "\tab\n", "lx:wq<CR>"),
    ("dot-cw", "aa bb cc\n", "cwX<Esc>w.w.:wq<CR>"),
    ("undo-subst", "a a\nb\n", ":%s/a/c/g<CR>u:wq<CR>"),
    ("ctrl-u", LINES100, "50G<C-u>dd:wq<CR>"),
    ("P-linewise-count", "a\nb\n", "jyy2P:wq<CR>"),
    ("dot-visual-d", "1\n2\n3\n4\n5\n6\n", "Vjd.:wq<CR>"),
    ("de-db", "one two three\n", "wwdeb2db:wq<CR>"),
    ("redo-many", "abcdef\n", "xxxxuuuu3<C-r>:wq<CR>"),
    ("insert-arrows", "ab\ncd\n", "ix<Right>y<Down>z<Esc>:wq<CR>"),
]

VIM_ARGV = ["-u", "NONE", "-N", "-i", "NONE", "-n", "--noplugin", "-c", "set laststatus=2 bs=2 shortmess+=I"]


def edit(argv, keys, cwd, rows=24, cols=80):
    p = Pty(argv, rows, cols, cwd=cwd, env=T.env())
    p.ready()  # keys typed before the editor is in raw mode would be echoed by the line discipline
    for ch in parse(keys):
        p.send(ch, 0.08 if ch.startswith("\x1b") else 0.03)
    return p, p.wait(20)


def scenario(name, init, keys, expected=None, fname="t.txt"):
    who_list = ["ours"] + (["vim"] if expected is None else [])
    results = {}
    for who in who_list:
        d = os.path.join(T.out, "scenarios", name, who)
        os.makedirs(d, exist_ok=True)
        for f in os.listdir(d): os.unlink(os.path.join(d, f))
        if init is not None:
            with open(os.path.join(d, fname), "wb") as f: f.write(init.encode())
        argv = [VI, fname] if who == "ours" else [VIM] + VIM_ARGV + [fname]
        p, st = edit(argv, keys, d)
        path = os.path.join(d, fname)
        results[who] = (open(path, "rb").read() if os.path.exists(path) else None, st)
    ours, st = results["ours"]
    want = expected if expected is not None else results["vim"][0]
    T.check("scenario " + name, ours == want and st == 0, "got %r, want %r, status %r" % (ours, want, st))


# ---- 1. file scenarios ----
skipped = 0
for sc in SCEN:
    if T.only and T.only not in sc[0]: continue
    if len(sc) < 4 and not VIM:
        skipped += 1; continue
    scenario(*sc)
if skipped:
    T.note("vim not found: %d scenarios that compare with Vim skipped" % skipped)
    print("  SKIP  %d scenarios that compare with Vim: vim is not on PATH" % skipped)

# ---- 2. screen checks ----
D = os.path.join(T.out, "screen")
os.makedirs(D, exist_ok=True)
check = T.check


def hexc(x): return ((x >> 16) & 255, (x >> 8) & 255, x & 255)


DECK = dict(bg=0x282828, fg=0xebdbb2, red=0xfb4934, yellow=0xfabd2f, green=0xb8bb26, aqua=0x8ec07c, purple=0xd3869b, grey=0x928374, orange=0xfe8019, bg2=0x504945)
BRAND = dict(bg=0x0e362e, fg=0xede6c5, orange=0xfe7700, yellow=0xffc72e, aqua=0xadc787, red=0xfc413a)


def start(fname, content, rows=24, cols=80, theme="deck"):
    with open(os.path.join(D, fname), "w") as f: f.write(content)
    T.set_theme(theme)
    p = Pty([VI, fname], rows, cols, cwd=D, env=T.env())
    p.ready()
    return p


def keys(p, k):
    """Type keys, then wait until vi has answered (new output) and gone quiet."""
    before = len(p.out)
    for ch in parse(k): p.send(ch, 0.08 if ch.startswith("\x1b") else 0.04)
    p.answered(before)


def find(sc, text, row=None):
    rows = [row] if row is not None else range(sc.rows)
    for r in rows:
        c = sc.text(r).find(text)
        if c >= 0: return r, c
    return (0, 0)


def fg_at(sc, text, dx=0):
    r, c = find(sc, text)
    return sc.grid[r][c + dx].fg


if not T.only or "screen" in T.only:
    # C file: syntax colours, statusline, numbers
    p = start("t.c", CSRC)
    sc = p.screen()
    check("screen: alternate screen entered", b"\x1b[?1049h" in p.out)
    st = sc.text(22)
    check("screen: statusline mode block", st.startswith(" -- NORMAL -- "), st)
    check("screen: statusline file path centred", "t.c" in st and abs(st.find("t.c") - 40) < 15, st)
    check("screen: statusline line:col in yellow block", "1:1" in st and sc.grid[22][st.find("1:1")].bg == hexc(DECK["yellow"]))
    check("screen: statusline mode block background", sc.grid[22][2].bg == hexc(DECK["bg2"]))
    check("screen: statusline club mark", "❯42▌" in st, st)
    check("screen: C type keyword coloured (int: yellow)", fg_at(sc, "int main") == hexc(DECK["yellow"]))
    check("screen: C keyword coloured (return: red)", fg_at(sc, "return") == hexc(DECK["red"]))
    check("screen: C string coloured (green)", fg_at(sc, '"hi', 1) == hexc(DECK["green"]))
    check("screen: C number coloured (purple)", fg_at(sc, "42") == hexc(DECK["purple"]))
    check("screen: C line comment coloured (grey)", fg_at(sc, "// say", 3) == hexc(DECK["grey"]))
    check("screen: C block comment across lines (grey)", fg_at(sc, "spanning") == hexc(DECK["grey"]))
    check("screen: C preprocessor coloured (aqua)", fg_at(sc, "#include") == hexc(DECK["aqua"]))
    check("screen: tab expanded to 8 columns", find(sc, "printf")[1] == 8)
    check("screen: tilde lines after the end", sc.text(10).startswith("~"))
    keys(p, ":set nu<CR>")
    sc = p.screen()
    check("screen: :set nu shows numbers", sc.text(0).startswith("  1 #include") and sc.text(6).startswith("  7 }"))
    check("screen: current line number highlighted", sc.grid[0][2].fg == hexc(DECK["yellow"]))
    render(sc, os.path.join(T.out, "vi_deck_c.png"))
    keys(p, "jji")
    sc = p.screen()
    check("screen: insert mode shows -- INSERT --", sc.text(22).startswith(" -- INSERT -- ") and sc.grid[22][2].bg == hexc(DECK["orange"]))
    check("screen: statusline line:col follows the cursor", "3:1" in sc.text(22), sc.text(22))
    before = len(p.out)
    keys(p, "X")
    delta = len(p.out) - before
    check("screen: typing one char redraws only changed rows (%d bytes)" % delta, 0 < delta < 1500)
    keys(p, "<Esc>Vj")
    sc = p.screen()
    check("screen: visual line mode shows -- V-LINE --", sc.text(22).startswith(" -- V-LINE -- "))
    check("screen: visual selection highlighted", sc.grid[2][10].bg == hexc(DECK["bg2"]) and sc.grid[3][10].bg == hexc(DECK["bg2"]))
    render(sc, os.path.join(T.out, "vi_deck_visual.png"))
    keys(p, "<Esc>:")
    check("screen: command line mode", p.screen().text(23).startswith(":") and p.screen().text(22).startswith(" -- COMMAND -- "))
    keys(p, "set nonu<CR>")
    check("screen: :set nonu hides numbers", p.screen().text(0).startswith("#include"))
    keys(p, ":q<CR>")
    check("screen: modified buffer refuses :q", "E37" in p.screen().text(23))
    check("screen: [+] shown for a modified buffer", "[+]" in p.screen().text(22))
    keys(p, ":q!<CR>")
    st = p.wait()
    check("screen: leaves alternate screen and restores", st == 0 and p.out.rfind(b"\x1b[?1049l") > p.out.rfind(b"\x1b[?1049h"))
    check("screen: no malformed escapes", not p.screen().errors, repr(p.screen().errors[:3]))

    # Markdown in the brand theme
    p = start("notes.md", "# Heading one\n\nSome text with `code` here.\n\n## Second\n- item one\n- item two\n", theme="brand")
    sc = p.screen()
    r, c = find(sc, "Heading one")
    check("screen: markdown heading coloured (brand orange, bold)", sc.grid[r][c].fg == hexc(BRAND["orange"]) and sc.grid[r][c].bold)
    check("screen: markdown code span coloured (sage)", fg_at(sc, "code") == hexc(BRAND["aqua"]))
    check("screen: brand background", sc.grid[3][5].bg == hexc(BRAND["bg"]))
    check("screen: brand statusline yellow block", sc.grid[22][max(0, sc.text(22).find("1:1"))].bg == hexc(BRAND["yellow"]))
    keys(p, "Gi")
    render(p.screen(), os.path.join(T.out, "vi_brand_md.png"))
    keys(p, "<Esc>:q<CR>")
    check("screen: brand: quits", p.wait() == 0)

    # scrolling a long file, messages
    p = start("long.txt", LINES100)
    keys(p, "G")
    sc = p.screen()
    check("screen: G scrolls to the end", sc.text(21).startswith("line 100") and "100:1" in sc.text(22))
    keys(p, "gg/line 50<CR>")
    sc = p.screen()
    check("screen: search jumps and shows the match", find(sc, "line 50") != (0, 0) and "50:1" in sc.text(22))
    keys(p, "/nomatch<CR>")
    check("screen: search failure message", "E486" in p.screen().text(23))
    keys(p, ":w<CR>")
    check("screen: write message", '"long.txt" 100L, 792B written' in p.screen().text(23), p.screen().text(23))
    keys(p, ":q<CR>")
    p.wait()

    # UTF-8 cursor
    p = start("u.txt", "héllo wörld → ok\n")
    keys(p, "ll")
    check("screen: UTF-8 cursor column counts characters", "1:3" in p.screen().text(22))
    keys(p, "$")
    check("screen: UTF-8 $ on last char", "1:16" in p.screen().text(22))
    keys(p, ":q<CR>")
    p.wait()

# ---- 3. narrow terminal, theme file ----
if not T.only or "narrow" in T.only or "theme" in T.only:
    BRAND_BG, DECK_BG = (0x0e, 0x36, 0x2e), (0x28, 0x28, 0x28)
    long = "alpha beta gamma delta epsilon zeta eta theta iota kappa lambda mu nu xi omicron pi rho sigma\n"
    with open(os.path.join(D, "w40.txt"), "w") as f: f.write(long * 3)
    T.set_theme("deck")
    p = Pty([VI, "w40.txt"], 20, 40, cwd=D, env=T.env()); p.ready()
    sc = p.screen()
    words = set(long.split())
    rows = [sc.text(r).rstrip() for r in range(18) if sc.text(r).strip() and not sc.text(r).startswith("~")]
    check("narrow: 40 cols, nothing wraps in the terminal", sc.wraps == 0)
    check("narrow: soft wrap keeps words whole", rows and all(all(x in words for x in r.split()) for r in rows))
    check("narrow: statusline fits", sc.text(18).startswith(" -- NORMAL --") and "1:1" in sc.text(18))
    p.send("$", 0)
    check("narrow: cursor follows to the wrapped end", p.sees(lambda sc: sc.r >= 2).r >= 2)
    p.send(":set nowrap\r", 0)
    check("narrow: :set nowrap scrolls sideways instead", "sigma" in p.sees(lambda sc: "sigma" in sc.text(0)).text(0))
    p.send(":q\r"); p.wait()

    T.set_theme("brand")
    p = Pty([VI, "x.md"], 20, 60, cwd=D, env=T.env(THEME="deck")); p.ready()
    check("theme: the theme file wins over $THEME", p.screen().grid[5][10].bg == BRAND_BG)
    T.set_theme("deck")
    # vi re-reads the theme file at most once a second, on a redraw: press Ctrl-L until it shows
    ok, end = False, time.time() + 10
    while not ok and time.time() < end:
        p.pump(1.1); p.send("\x0c", 0)
        ok = p.sees(lambda sc: sc.grid[5][10].bg == DECK_BG, 1.0).grid[5][10].bg == DECK_BG
    check("theme: Ctrl-L picks up the new theme", ok)
    p.send(":q!\r"); p.wait()

T.finish()
