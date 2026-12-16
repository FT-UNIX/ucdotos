#!/bin/sh
# The kernel module alone with -fno-jump-tables on main 50f5c9c (asked by the development stream,
# 2026-11-29): build-kj in opt-kz is a copy of build-n with only kernel.wasm rebuilt,
# CFLAGS given on make's command line as for build-kz. Same image. Load below 5, no lock.
R=${UC_ROOT:-$HOME/uc-os}; W=$R/.worktrees; LOCK=$R/.track/bench.lock
gate() { q=0; while :; do if awk '{exit !($1<5)}' /proc/loadavg && [ ! -d $LOCK ]; then q=$((q+1)); else q=0; fi; [ $q -ge 2 ] && break; sleep 20; done; }
export TMPDIR=$W/opt-size/build-tmp SOURCE_DATE_EPOCH=1795651200
cd $W/opt-kz || exit 1
gate
[ -d build-kj ] || command cp -a build-n build-kj
nice -n 19 make -B B=build-kj build-kj/kernel.wasm 'CFLAGS=-O2 -fno-jump-tables -ffreestanding -nostdlib -fvisibility=hidden $(WARN)' > build-log/make-kj.txt 2>&1
echo "build-kj: make exit $?, lines $(wc -l < build-log/make-kj.txt), warnings $(grep -ci warning build-log/make-kj.txt), kernel $(wc -c < build-kj/kernel.wasm) bytes (build-n $(wc -c < build-n/kernel.wasm))"
command cp build-kj/kernel.wasm build-kj/dist/kernel.wasm
cmp -s build-n/initrd.tar build-kj/initrd.tar && echo "same image file"
for b in build-n build-kj; do echo "$b br_table: $(llvm-objdump -d $b/kernel.wasm 2>/dev/null | grep -c br_table)"; done
gate
echo "build-kj ktest: $(nice -n 19 timeout 200 node tools/run.mjs --build=build-kj --init=/bin/ktest 2>&1 | grep -a 'ktest:' | tail -1)"
