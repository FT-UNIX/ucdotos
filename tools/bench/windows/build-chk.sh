#!/bin/sh
# Build and test the checking copy shim on main 1a934da (.worktrees/opt-chk, B=build-c), then
# the worker prototype's variants with it. Every step waits while the quiet lock exists, while
# the load is 5 or more, and also while it is below 3.5 (a quiet laptop belongs to the gate).
R=${UC_ROOT:-$HOME/uc-os}; T=$R/.worktrees/opt-chk; LOCK=$R/.track/bench.lock
gate() { until awk '{exit !($1<5 && $1>=3.5)}' /proc/loadavg && [ ! -d $LOCK ]; do sleep 20; done; }
cd $T || exit 1; mkdir -p build-log; export TMPDIR=$T/build-log
step() { # NAME TIMEOUT COMMAND...
  name=$1; to=$2; shift 2; gate; t=$(date +%s)
  nice -n 19 timeout $to "$@" > build-log/$name.txt 2>&1; rc=$?
  echo "$name: exit $rc in $(( $(date +%s) - t )) s, ended $(date +%H:%M:%S), load $(cut -d' ' -f1 /proc/loadavg)"
  return $rc
}
step make 900 make B=build-c dist || { tail -5 build-log/make.txt; exit 1; }
echo "  warnings $(grep -ci warning build-log/make.txt), kernel $(wc -c < build-c/kernel.wasm), initrd $(wc -c < build-c/initrd.tar)"
step suites 900 make B=build-c test; grep -a 'ok  \|FAIL\|suites' build-log/suites.txt
[ "$1" = proto ] || exit 0
step proto-make 1800 make -f tools/worker-proto/proto.mk B=build-c || { tail -5 build-log/proto-make.txt; exit 1; }
step proto-ab 300 node tools/worker-proto.mjs --build=build-c/proto/run --init=/bin/sh "--input=echo hi | wproto-b basic -\necho hi | wproto-a basic -\nexit\n" --check; tail -12 build-log/proto-ab.txt | cut -c1-200
step proto-a-libc 300 node tools/worker-proto.mjs --build=build-c/proto/run-a --init=/bin/libctest; tail -2 build-log/proto-a-libc.txt | cut -c1-200
step proto-b-libc 300 node tools/worker-proto.mjs --build=build-c/proto/run-b --init=/bin/libctest --check; tail -2 build-log/proto-b-libc.txt | cut -c1-200
echo "build-chk done $(date +%H:%M:%S)"
