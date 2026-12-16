#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Make a benchmark image: the image of a build directory plus the trace files, as
# /usr/share/alloc/*.atr, in a build directory of its own that tools/run.mjs,
# tools/browser.mjs and tools/bench/ab.mjs can use like any other.
#   sh tools/bench/alloc/mkimage.sh BUILD OUT [TRACEDIR]
#   e.g. sh tools/bench/alloc/mkimage.sh build-a-bt build-ab-bt build-alloc-traces/set
# OUT/dist (for the browser) holds hard links to the image, not second copies.
set -e
B=$1; OUT=$2; T=${3:-build-alloc-traces/set}
case "$OUT" in build*) ;; *) echo "OUT must be a build directory (build...)"; exit 2 ;; esac
S=$T/../stage
mkdir -p "$OUT/dist" "$OUT/bin" "$S/usr/share/alloc"
for f in "$T"/*.atr; do ln -f "$f" "$S/usr/share/alloc/"; done
\cp -f "$B/kernel.wasm" "$B/initrd.tar" "$OUT/"
\cp -f "$B"/bin/* "$OUT/bin/"
tar --format=ustar --owner=0 --group=0 -C "$S" -rf "$OUT/initrd.tar" ./usr/share/alloc
\cp -f boot/index.html boot/page.mjs boot/host.mjs boot/keys.mjs "$OUT/kernel.wasm" "$OUT/dist/"
ln -f "$OUT/initrd.tar" "$OUT/dist/initrd.tar"
echo "  IMAGE $OUT ($(wc -c < "$OUT/initrd.tar") bytes)"
