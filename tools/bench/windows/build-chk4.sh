#!/bin/sh
# Third part: the whole worker prototype build in opt-chk with the development stream's fix to
# tools/worker-proto/yield-cc.sh applied (build-log/wp-fix-yield-cc.diff), then the mixed
# image under Node, changed against a baseline (pristine kernel, pristine boot/ of opt-n0).
R=${UC_ROOT:-$HOME/uc-os}; W=$R/.worktrees; T=$W/opt-chk; LOCK=$R/.track/bench.lock
gate() { until awk '{exit !($1<5 && $1>=3.5)}' /proc/loadavg && [ ! -d $LOCK ]; do sleep 20; done; }
cd $T || exit 1; export TMPDIR=$T/build-log
step() { name=$1; to=$2; shift 2; gate; t=$(date +%s)
  nice -n 19 timeout $to "$@" > build-log/$name.txt 2>&1; rc=$?
  echo "$name: exit $rc in $(( $(date +%s) - t )) s, ended $(date +%H:%M:%S), load $(cut -d' ' -f1 /proc/loadavg); $(tail -1 build-log/$name.txt | cut -c1-100)"; return $rc; }
step proto-make3 2400 make -f tools/worker-proto/proto.mk B=build-c || { grep -a -B2 -A3 'rror' build-log/proto-make3.txt | head -20 | cut -c1-200; exit 1; }
mkdir -p build-c/proto/base
cp build-c/proto/run/initrd.tar build-c/proto/base/initrd.tar; cp $W/opt-n0/build-n/kernel.wasm build-c/proto/base/kernel.wasm
IN='echo hi | wproto-b basic -\necho hi | wproto-a basic -\nwproto basic\nwproto-y basic\nexit\n'
step proto-mixed 300 node tools/worker-proto.mjs --build=build-c/proto/run --init=/bin/sh "--input=$IN" --check
step base-mixed 300 node $W/opt-n0/tools/worker-proto.mjs --build=../opt-chk/build-c/proto/base --init=/bin/sh "--input=$IN" --check
f() { grep -a -v 't=[0-9.]* ms\|ns per\|us per\| ms$' build-log/$1.txt; }
f base-mixed > build-log/m1; f proto-mixed > build-log/m2
echo "mixed run, baseline against changed (lines with times left out): $(wc -l < build-log/m1) and $(wc -l < build-log/m2) lines"; diff build-log/m1 build-log/m2 | cut -c1-170 | head -30
grep -a -c 'FAIL\|fail\|crash' build-log/proto-mixed.txt build-log/base-mixed.txt
echo "build-chk4 done $(date +%H:%M:%S)"
