#!/bin/sh
# Baseline for the worker prototype's ktest runs: the same two images (run-a, run-b of
# opt-chk/build-c) with the PRISTINE kernel of main 1a934da (opt-n0/build-n/kernel.wasm) and
# the pristine boot/ and tools/ of opt-n0. The programs are the same bytes in both: the
# change is in the kernel and in boot/ only. Then the changed approach B run again with a
# longer limit. Same gating as build-chk.sh.
R=${UC_ROOT:-$HOME/uc-os}; W=$R/.worktrees; T=$W/opt-chk; LOCK=$R/.track/bench.lock
gate() { until awk '{exit !($1<5 && $1>=3.5)}' /proc/loadavg && [ ! -d $LOCK ]; do sleep 20; done; }
cd $T || exit 1; export TMPDIR=$T/build-log
for v in a b; do
  mkdir -p build-c/proto/base-$v
  cp build-c/proto/run-$v/initrd.tar build-c/proto/base-$v/initrd.tar
  cp $W/opt-n0/build-n/kernel.wasm build-c/proto/base-$v/kernel.wasm
done
echo "kernels: changed $(wc -c < build-c/proto/run-a/kernel.wasm), baseline $(wc -c < build-c/proto/base-a/kernel.wasm)"
step() { name=$1; to=$2; shift 2; gate; t=$(date +%s)
  nice -n 19 timeout $to "$@" > build-log/$name.txt 2>&1; rc=$?
  echo "$name: exit $rc in $(( $(date +%s) - t )) s, ended $(date +%H:%M:%S), load $(cut -d' ' -f1 /proc/loadavg); $(tail -1 build-log/$name.txt | cut -c1-80)"; }
step base-a-ktest 420 node $W/opt-n0/tools/worker-proto.mjs --build=../opt-chk/build-c/proto/base-a --init=/bin/ktest
step base-b-ktest 660 node $W/opt-n0/tools/worker-proto.mjs --build=../opt-chk/build-c/proto/base-b --init=/bin/ktest --check
step proto-b-ktest2 660 node tools/worker-proto.mjs --build=build-c/proto/run-b --init=/bin/ktest --check
l() { grep -a '^  ok\|^  FAIL' build-log/$1.txt; }
echo "A, baseline against changed:"; l base-a-ktest > build-log/l1; l proto-a-ktest > build-log/l2; diff build-log/l1 build-log/l2 | cut -c1-170; echo "  ($(wc -l < build-log/l1) and $(wc -l < build-log/l2) lines)"
echo "B, baseline against changed:"; l base-b-ktest > build-log/l3; l proto-b-ktest2 > build-log/l4; diff build-log/l3 build-log/l4 | cut -c1-170; echo "  ($(wc -l < build-log/l3) and $(wc -l < build-log/l4) lines)"
echo "build-chk3 done $(date +%H:%M:%S)"
