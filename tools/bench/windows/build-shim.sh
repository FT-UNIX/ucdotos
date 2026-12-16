#!/bin/sh
# Build main 6f121c3 once in opt-main, give opt-shim a copy of the build and remake only its dist
# (the two trees differ in boot/host.mjs alone), then the suites on the shim tree.
# Starts nothing while the quiet lock exists or the load is 5 or more.
W=${UC_ROOT:-$HOME/uc-os}/.worktrees; LOCK=${UC_ROOT:-$HOME/uc-os}/.track/bench.lock
gate() { until awk '{exit !($1<5)}' /proc/loadavg && [ ! -d $LOCK ]; do sleep 15; done; }
export SOURCE_DATE_EPOCH=1795651200
cd $W/opt-main || exit 1; mkdir -p build-log; export TMPDIR=$PWD/build-log
gate; echo "main build start $(date +%H:%M:%S) load $(cut -d' ' -f1 /proc/loadavg)"
nice -n 19 make B=build-m dist > build-log/make.txt 2>&1; echo "main make exit $? $(date +%H:%M:%S) warnings $(grep -ci warning build-log/make.txt)"
[ -e build-m/dist/kernel.wasm ] || { tail -5 build-log/make.txt; exit 1; }
cd $W/opt-shim || exit 1; mkdir -p build-log; export TMPDIR=$PWD/build-log
[ -e build-m ] || command cp -a $W/opt-main/build-m build-m
gate; nice -n 19 make B=build-m dist > build-log/make.txt 2>&1; echo "shim make exit $? $(date +%H:%M:%S); lines of make output $(wc -l < build-log/make.txt)"
cmp build-m/kernel.wasm $W/opt-main/build-m/kernel.wasm && cmp build-m/initrd.tar $W/opt-main/build-m/initrd.tar && echo "kernel and initrd identical in the two trees"
cmp -s build-m/dist/host.mjs boot/host.mjs && echo "shim dist carries the changed host.mjs"; cmp -s build-m/dist/host.mjs $W/opt-main/build-m/dist/host.mjs && echo "ERROR: dist host.mjs equal in both trees"
gate; echo "suites on the shim tree start $(date +%H:%M:%S) load $(cut -d' ' -f1 /proc/loadavg)"
nice -n 19 make B=build-m test > build-log/test.txt 2>&1; echo "make test exit $? $(date +%H:%M:%S)"
grep -a "checks\|passed\|FAIL\|fail" build-log/test.txt | tail -14 | cut -c1-160
