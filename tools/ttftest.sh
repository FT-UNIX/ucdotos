#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Native checks of the font rasterizer and drawing library (libgfx) with tools/ttftest.c.
#   sh tools/ttftest.sh [build-dir]        (binaries go to build-dir/native/ttf)
# A pass means, for every font in rootfs/usr/share/fonts:
#   info   the font opens and every glyph renders at 16 px (fail=0)
#   box    full blocks tile with no seam, U+2502 has ink on every pixel row
#   fuzz   1500 mutated copies (TTF_FUZZ=N to change) open and render with no AddressSanitizer
#          or UBSan fault
# plus: blend has 0 mismatches over every (alpha, colour, destination) triple, and, if FreeType
# and python3 are installed, glyph advances and ink boxes match FreeType's unhinted rendering
# within 1 px (see tools/ttfcompare.py for why not exactly).
B=${1:-build}
cd "$(dirname "$0")/.." || exit 1
D=$B/native/ttf
mkdir -p "$D"
CC=${CC:-cc}
SRC="tools/ttftest.c libgfx/ttf.c libgfx/gfx.c"
command -v "$CC" >/dev/null || { echo "ttftest: SKIPPED: no C compiler ($CC)"; exit 77; }
$CC -O2 -Ilibgfx -o "$D/ttftest" $SRC -lm || { echo "ttftest: build failed"; exit 1; }
ASAN="-g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all"
if ! $CC $ASAN -Ilibgfx -o "$D/ttftest_asan" $SRC -lm 2>"$D/asan-build.log"; then
  echo "  note: this compiler cannot build with -fsanitize=address,undefined: fuzzing without sanitizers"
  cp "$D/ttftest" "$D/ttftest_asan"
fi
pass=0 fail=0
N=${TTF_FUZZ:-1500} # mutations per font
check() { # name, condition already evaluated as $?
  if [ "$2" -eq 0 ]; then pass=$((pass + 1)); echo "  ok    $1"; else fail=$((fail + 1)); echo "  FAIL  $1"; fi
}
for f in rootfs/usr/share/fonts/*.ttf; do
  n=$(basename "$f" .ttf)
  out=$("$D/ttftest" info "$f")
  echo "$out" | grep -q ": open=0 " && echo "$out" | grep -q "rendered all glyphs at 16px: ok=[0-9]* fail=0$"
  check "$n: opens, every glyph renders" $?
  out=$("$D/ttftest" box "$f" "$D/box-$n.ppm" 16)
  echo "$out" | grep -q "^block tiling: 0 of " && echo "$out" | grep -q "^vertical line U+2502: 0 of "
  check "$n: box drawing tiles without seams" $?
  out=$("$D/ttftest_asan" fuzz "$f" "$N" 1 2>&1)
  r=$?
  [ $r -eq 0 ] && echo "$out" | grep -q "^fuzz: $N mutations"
  check "$n: $N mutated fonts, no fault" $?
  [ $r -eq 0 ] || echo "$out" | tail -20
done
"$D/ttftest" blend >/dev/null
check "blend formula exact for all 16777216 triples" $?
if ! command -v python3 >/dev/null; then
  echo "  SKIP  comparison with FreeType: python3 not found"
elif ! { command -v pkg-config >/dev/null && pkg-config --exists freetype2; }; then
  echo "  SKIP  comparison with FreeType: FreeType development files not found (pkg-config freetype2)"
else
  $CC -O2 $(pkg-config --cflags freetype2) -o "$D/ttftest_ft" tools/ttftest_ft.c $(pkg-config --libs freetype2)
  for f in rootfs/usr/share/fonts/*.ttf; do
    n=$(basename "$f" .ttf)
    out=$(python3 tools/ttfcompare.py "$D/ttftest" "$D/ttftest_ft" "$f" "$D")
    r=$?
    check "$n: glyph positions match FreeType ($(echo "$out" | tail -1))" $r
    echo "$out" | grep '^    '
  done
fi
echo "ttftest: $((pass + fail)) checks, $pass passed, $fail failed"
[ $fail -eq 0 ]
