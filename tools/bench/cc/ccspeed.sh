#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# How long does cc take to compile its own files inside UC.OS, and where does the time go?
# Builds an image with sh, cc and ld, puts the compiler's sources at /src/cc, replaces
# /bin/cc by a build that prints its phase times when CC_PHASES is set (the driver from
# CC-SRC-DIR/main.c, see build-cand/phases), and compiles parse.c, gen.c and pp.c three
# times each under tools/run.mjs. Timing: run it through quiet.sh.
# usage: sh tools/bench/cc/ccspeed.sh IMAGE-BUILD-DIR CC-SRC-DIR     (CC-SRC-DIR: a copy of bin/cc with the timing driver)
#        sh tools/bench/cc/ccspeed.sh IMAGE-BUILD-DIR run            (run again, image already made)
set -eu
B=$1; SRC=$2
cd "$(cd "$(dirname "$0")/../../.." && pwd)"
if [ "$SRC" != run ]; then
  nice -n 19 make -s B="$B" PROGS="sh cc ld"
  clang --target=wasm32-unknown-unknown -O2 -ffreestanding -nostdlib -fvisibility=hidden -w -Ilibc/include \
    -Wl,--entry=_start -Wl,-z,stack-size=1048576 -Wl,--stack-first -o "$B/root/bin/cc" "$B/obj/crt0_2.o" "$SRC"/*.c "$B/libc.a"
  mkdir -p "$B/root/src/cc"
  command cp -f bin/cc/*.c bin/cc/*.h "$B/root/src/cc/"
  {
    echo "cd /src/cc"
    for r in 1 2 3; do for f in parse gen pp; do echo "CC_PHASES=1 cc -c $f.c -o /tmp/$f.o"; done; done
    echo "exit"
  } > "$B/root/src/ccspeed.sh"
  tar --format=ustar --owner=0 --group=0 -C "$B/root" -cf "$B/initrd.tar" .
  echo "ccspeed: image in $B, /bin/cc is $(wc -c < "$B/root/bin/cc") bytes (the Makefile's own build: $(wc -c < "$B/bin/cc")), ld $(wc -c < "$B/bin/ld")"
fi
timeout 60 node tools/run.mjs --build="$B" --init=/bin/sh --input='sh /src/ccspeed.sh\nexit\n' 2>&1 | grep PHASES
