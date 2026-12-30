# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare glyph positions of our rasterizer (ttftest glyph) with FreeType's (ttftest_ft), unhinted.

  python3 tools/ttfcompare.py TTFTEST TTFTEST_FT FONT WORKDIR

For each glyph and size it compares the advance and the ink box: the rows and columns with any
coverage, in pen coordinates. The raw bitmap boxes are not compared, because FreeType's often
carries an empty column more. Antialiased edges differ slightly between the two rasterizers
(measured on 2026-11-26: up to 1 px on some edges of about 2% of the glyphs), so a glyph passes
when its advance is equal and every edge of its ink box is within TOLERANCE pixels.
Prints the glyphs that fail and exits 1 if there is any.
"""
import os, subprocess, sys

TOLERANCE = 1
ours, ft, font, work = sys.argv[1:5]
CODEPOINTS = list(range(33, 127)) + [0x2500, 0x2502, 0x250C, 0x2580, 0x2584, 0x2588, 0xE0B0, 0xE0B2]


def ink(cmd, pgm):
    w, h, left, top, adv = map(int, subprocess.run(cmd + [pgm], capture_output=True, text=True, check=True).stdout.split())
    data = open(pgm, "rb").read().split(b"\n", 3)
    pw, ph = map(int, data[1].split())
    px = data[3]
    xs = [x for y in range(ph) for x in range(pw) if px[y * pw + x]]
    ys = [y for y in range(ph) for x in range(pw) if px[y * pw + x]]
    box = (left + min(xs), top - min(ys), left + max(xs), top - max(ys)) if xs else None
    return box, adv


bad = total = exact = 0
for px in (16, 24):
    for cp in CODEPOINTS:
        total += 1
        (ba, aa) = ink([ours, "glyph", font, str(cp), str(px)], os.path.join(work, "a.pgm"))
        (bb, ab) = ink([ft, font, str(cp), str(px)], os.path.join(work, "b.pgm"))
        if (ba, aa) == (bb, ab):
            exact += 1
            continue
        if aa == ab and ba and bb and all(abs(x - y) <= TOLERANCE for x, y in zip(ba, bb)):
            continue
        bad += 1
        if bad <= 5: print("    U+%04X at %d px: ours box %r advance %d, FreeType box %r advance %d" % (cp, px, ba, aa, bb, ab))
print("%d glyphs, %d identical, %d within %d px, %d differ more" % (total, exact, total - exact - bad, TOLERANCE, bad))
sys.exit(1 if bad else 0)
