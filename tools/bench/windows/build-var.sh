#!/bin/sh
W=${UC_ROOT:-$HOME/uc-os}/.worktrees; LOCK=${UC_ROOT:-$HOME/uc-os}/.track/bench.lock
gate() { until awk '{exit !($1<5)}' /proc/loadavg && [ ! -d $LOCK ]; do sleep 15; done; }
export SOURCE_DATE_EPOCH=1795651200
cd $W/opt-var || exit 1; mkdir -p build-log; export TMPDIR=$PWD/build-log
[ -e build-b ] || command cp -a $W/opt-main/build-m build-b
gate; echo "opt-var start $(date +%H:%M:%S) load $(cut -d' ' -f1 /proc/loadavg)"
nice -n 19 make B=build-b dist > build-log/make.txt 2>&1; echo "opt-var make exit $? $(date +%H:%M:%S) lines $(wc -l < build-log/make.txt) warnings $(grep -ci warning build-log/make.txt)"; grep -i "error\|warning" build-log/make.txt | head -5 | cut -c1-200
tar tf build-b/initrd.tar | grep -c "bin/copybench$"
cmp build-b/kernel.wasm $W/opt-main/build-m/kernel.wasm && echo "opt-var kernel identical to main's"
cd $W/opt-varchk || exit 1; mkdir -p build-log; export TMPDIR=$PWD/build-log
[ -e build-b ] || command cp -a $W/opt-var/build-b build-b
gate; nice -n 19 make B=build-b dist > build-log/make.txt 2>&1; echo "opt-varchk make exit $? $(date +%H:%M:%S) lines $(wc -l < build-log/make.txt)"; grep -i "error\|warning" build-log/make.txt | head -5 | cut -c1-200
cmp -s build-b/kernel.wasm $W/opt-var/build-b/kernel.wasm && echo "ERROR: chk kernel equals base kernel"; cmp build-b/initrd.tar $W/opt-var/build-b/initrd.tar && echo "initrd identical in opt-var and opt-varchk"
wc -c build-b/kernel.wasm $W/opt-var/build-b/kernel.wasm | head -2
