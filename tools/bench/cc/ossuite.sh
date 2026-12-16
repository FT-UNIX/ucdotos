#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Run the system suites (ktest, libctest, sh-tests) with programs built by a given
# native cc. Like bin/cc/tests/os.sh, but the compiler is a path, so a patched cc built
# somewhere else can be checked without touching bin/cc.
# usage: sh tools/bench/cc/ossuite.sh OS-BUILD-DIR CC-BUILD-DIR /path/to/native/cc ["progs built by cc"]
#   OS-BUILD-DIR  an image build directory of its own (made here if missing)
#   CC-BUILD-DIR  holds native/ld and sysroot/ (sh bin/cc/tests/build.sh CC-BUILD-DIR)
set -u
B=$1; CB=$2; CCBIN=$3
CCPROGS=${4:-"ktest libctest sh cat echo ls wc grep sort"}
cd "$(cd "$(dirname "$0")/../../.." && pwd)"
export ASAN_OPTIONS=detect_leaks=0
P="sh cat echo ls true false wc grep sort head tail seq uniq tee env mkdir rm rmdir mv cp touch pwd which kill sleep uname date ps hexdump yes clear bc man ktest libctest"
nice -n 19 make -s B="$B" PROGS="$P" || exit 1
mkdir -p "$B/native" "$B/sysroot"
command cp -f "$CCBIN" "$B/native/cc"
command cp -f "$CB/native/ld" "$B/native/ld"
command cp -rf "$CB/sysroot/." "$B/sysroot/"
fails=0
for p in $CCPROGS; do
  if nice -n 19 sh bin/cc/tests/buildall.sh "$B" $p >/dev/null; then command cp -f "$B/ccobj/$p" "$B/bin/$p" && touch "$B/bin/$p"; else echo "ossuite: cc could not build $p"; fails=$((fails+1)); fi
done
nice -n 19 make -s B="$B" PROGS="$P" >/dev/null || exit 1
for p in $CCPROGS; do cmp -s "$B/ccobj/$p" "$B/root/bin/$p" || { echo "ossuite: $p in the image is not the cc build"; fails=$((fails+1)); }; done
nice -n 19 timeout 60 node tools/run.mjs --build="$B" --init=/bin/ktest | tail -1
nice -n 19 timeout 60 node tools/run.mjs --build="$B" --init=/bin/libctest | tail -1
nice -n 19 timeout 60 node tools/run.mjs --build="$B" --init=/bin/sh --input='sh /usr/share/tests/sh-tests.sh\nexit\n' | grep -E "sh-tests:|FAIL" | tail -8
[ $fails -eq 0 ]
