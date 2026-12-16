#!/bin/sh
# Second part of build-chk.sh: the worker prototype images that do not need the yld variant
# (its build of bin/lx fails in the prototype's own compiler wrapper): run-a and run-b, then
# libctest with every process in a Worker, approach A and approach B with --check.
R=${UC_ROOT:-$HOME/uc-os}; T=$R/.worktrees/opt-chk; LOCK=$R/.track/bench.lock
gate() { until awk '{exit !($1<5 && $1>=3.5)}' /proc/loadavg && [ ! -d $LOCK ]; do sleep 20; done; }
cd $T || exit 1; export TMPDIR=$T/build-log
step() { name=$1; to=$2; shift 2; gate; t=$(date +%s)
  nice -n 19 timeout $to "$@" > build-log/$name.txt 2>&1; rc=$?
  echo "$name: exit $rc in $(( $(date +%s) - t )) s, ended $(date +%H:%M:%S), load $(cut -d' ' -f1 /proc/loadavg)"; return $rc; }
step proto-make2 1800 make -f tools/worker-proto/proto.mk B=build-c build-c/proto/run-a/initrd.tar build-c/proto/run-b/initrd.tar || { tail -5 build-log/proto-make2.txt | cut -c1-200; exit 1; }
step proto-a-libc 300 node tools/worker-proto.mjs --build=build-c/proto/run-a --init=/bin/libctest; tail -3 build-log/proto-a-libc.txt | cut -c1-200
step proto-b-libc 300 node tools/worker-proto.mjs --build=build-c/proto/run-b --init=/bin/libctest --check; tail -3 build-log/proto-b-libc.txt | cut -c1-200
step proto-a-ktest 300 node tools/worker-proto.mjs --build=build-c/proto/run-a --init=/bin/ktest; tail -3 build-log/proto-a-ktest.txt | cut -c1-200
step proto-b-ktest 300 node tools/worker-proto.mjs --build=build-c/proto/run-b --init=/bin/ktest --check; tail -3 build-log/proto-b-ktest.txt | cut -c1-200
echo "build-chk2 done $(date +%H:%M:%S)"
