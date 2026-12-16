#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Build ccbench: kernels.c compiled by clang -O2 (the project's flags), clang -O0, our cc,
# and any further compilers given, all linked into one program by wasm-ld.
# usage: sh tools/bench/cc/build.sh BUILD-DIR [NAME=/path/to/a/cc ...]
#   BUILD-DIR must hold native/cc and sysroot/ (sh bin/cc/tests/build.sh BUILD-DIR).
#   NAME=PATH adds a variant NAME compiled by the native cc at PATH (same sysroot).
#   NAME=PATH,FLAG[,FLAG] adds one compiled with extra flags, for example ccp=build-cc/native/cc,-DPROOF
#   OUT=dir   where the objects and the program go (default BUILD-DIR/ccbench).
#   BASE="o2 o0 cc"  which of the three standard variants to include.
set -eu
B=$1; shift
D=$(dirname "$0")
cd "$(cd "$D/../../.." && pwd)"
D=tools/bench/cc
O=${OUT:-$B/ccbench}
BASE=${BASE:-"o2 o0 cc"}
mkdir -p "$O"
export ASAN_OPTIONS=detect_leaks=0
CL="clang --target=wasm32-unknown-unknown -ffreestanding -nostdlib -fvisibility=hidden -w -Ilibc/include"
LDF="--entry=_start -z stack-size=1048576 --stack-first --fatal-warnings"
vars=""; objs=""
for v in $BASE; do
  case $v in
  o2) $CL -O2 -DV=o2 -c -o "$O/k.o2.o" $D/kernels.c ;;
  o0) $CL -O0 -DV=o0 -c -o "$O/k.o0.o" $D/kernels.c ;;
  cc) "$B/native/cc" --sysroot="$B/sysroot" -DV=cc -c -o "$O/k.cc.o" $D/kernels.c ;;
  *) echo "build: unknown base variant $v"; exit 2 ;;
  esac
  vars="$vars Y($v)"; objs="$objs $O/k.$v.o"
done
for a in "$@"; do
  n=${a%%=*}; p=${a#*=}; f=""
  case $p in *,*) f=$(echo "${p#*,}" | tr , ' '); p=${p%%,*} ;; esac
  "$p" --sysroot="$B/sysroot" -DV="$n" $f -c -o "$O/k.$n.o" $D/kernels.c
  vars="$vars Y($n)"; objs="$objs $O/k.$n.o"
done
$CL -O2 "-DVARIANTS=$vars" -c -o "$O/main.o" $D/main.c
wasm-ld $LDF -o "$O/ccbench" "$B/obj/crt0_2.o" "$O/main.o" $objs "$B/libc.a"
echo "built $O/ccbench:$vars"
