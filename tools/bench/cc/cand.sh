#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Candidate changes to bin/cc are kept as patch files in tools/bench/cc/patches/, each
# against the unmodified bin/cc, so each can be taken or left. This script works on them
# without touching bin/cc.
#
#   sh tools/bench/cc/cand.sh new NAME          copy bin/cc to build-cand/NAME/bin/cc (edit it there)
#   sh tools/bench/cc/cand.sh apply NAME [N2..] make build-cand/NAME from bin/cc plus patches/NAME.diff
#                                               (with more names: all those patches, into build-cand/NAME+N2..)
#   sh tools/bench/cc/cand.sh diff NAME [BASE]  write patches/NAME.diff from build-cand/NAME, against bin/cc
#                                               (or against the candidate BASE it is built on)
#   sh tools/bench/cc/cand.sh build NAME        native cc from build-cand/NAME (sanitizers on), in build-c-NAME/native/cc,
#                                               with ld, sysroot and libc taken from build-cc
#   sh tools/bench/cc/cand.sh fast NAME         the same without sanitizers, -O2 (build-c-NAME/native/cc-fast)
#   sh tools/bench/cc/cand.sh test NAME         the compiler's suite and 20 + 20 fuzz programs with that cc
#   sh tools/bench/cc/cand.sh os NAME           ktest, libctest and sh-tests with programs built by that cc
# Needs: sh bin/cc/tests/build.sh build-cc   (once)
set -eu
cmd=$1; shift
cd "$(cd "$(dirname "$0")/../../.." && pwd)"
export ASAN_OPTIONS=detect_leaks=0
N=$1
case $cmd in
new)
  mkdir -p "build-cand/$N/bin/cc"
  command cp -f bin/cc/*.c bin/cc/*.h "build-cand/$N/bin/cc/"
  ;;
apply)
  J=$(echo "$*" | tr ' ' '+')
  mkdir -p "build-cand/$J/bin/cc"
  command cp -f bin/cc/*.c bin/cc/*.h "build-cand/$J/bin/cc/"
  for n in "$@"; do patch -s -p1 -d "build-cand/$J" < "tools/bench/cc/patches/$n.diff"; done
  echo "build-cand/$J"
  ;;
diff)
  mkdir -p tools/bench/cc/patches
  : > "tools/bench/cc/patches/$N.diff"
  FROM=${2:+build-cand/$2/}
  for f in bin/cc/*.c bin/cc/*.h; do
    diff -u --label "a/$f" --label "b/$f" "$FROM$f" "build-cand/$N/$f" >> "tools/bench/cc/patches/$N.diff" || true
  done
  echo "patches/$N.diff: $(grep -c '^[+-][^+-]' "tools/bench/cc/patches/$N.diff") changed lines${2:+, on top of $2}"
  [ -n "${2:-}" ] || git apply --check "tools/bench/cc/patches/$N.diff"
  ;;
build|fast)
  B="build-c-$N"
  mkdir -p "$B/native"
  if [ $cmd = fast ]; then cc -O2 -w -o "$B/native/cc-fast" build-cand/$N/bin/cc/*.c
  else cc -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-format-truncation -fsanitize=address,undefined -o "$B/native/cc" build-cand/$N/bin/cc/*.c; fi
  command cp -f build-cc/native/ld "$B/native/ld"
  [ -e "$B/sysroot" ] || ln -s ../build-cc/sysroot "$B/sysroot"
  [ -e "$B/obj" ] || ln -s ../build-cc/obj "$B/obj"
  [ -e "$B/libc.a" ] || ln -s ../build-cc/libc.a "$B/libc.a"
  ;;
test)
  B="build-c-$N"
  sh bin/cc/tests/run.sh "$B" | tail -4
  sh bin/cc/tests/fuzz.sh "$B" ${2:-1} ${3:-20} | tail -3
  sh tools/bench/cc/fuzznv.sh "$B" ${2:-1} ${3:-20} | tail -3
  ;;
os)
  sh tools/bench/cc/ossuite.sh build-os build-cc "build-c-$N/native/cc"
  ;;
*) echo "cand: unknown command $cmd"; exit 2 ;;
esac
