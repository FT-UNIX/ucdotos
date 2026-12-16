#!/bin/sh
# The kernel module alone at -Oz, everything else at -O2, on main 50f5c9c (asked by
# the development stream, 2026-11-29). Tree opt-kz (detached, nothing in it edited). build-n: the normal
# -O2 build with dist. build-kz: a copy of build-n in which only kernel.wasm is rebuilt with
# CFLAGS -Oz given on make's command line (the kernel's link line is the only user of
# CFLAGS for that target; -B on that one target rebuilds only it); dist/kernel.wasm replaced.
# SOURCE_DATE_EPOCH fixed. Builds and checks wait for load below 5 and no quiet lock.
R=${UC_ROOT:-$HOME/uc-os}; W=$R/.worktrees; LOCK=$R/.track/bench.lock; O=$W/opt-size/build-tmp/t2
gate() { q=0; while :; do if awk '{exit !($1<5)}' /proc/loadavg && [ ! -d $LOCK ]; then q=$((q+1)); else q=0; fi; [ $q -ge 2 ] && break; sleep 20; done; }
export TMPDIR=$W/opt-size/build-tmp SOURCE_DATE_EPOCH=1795651200
gate
[ -d $W/opt-kz ] || git -C $R worktree add --detach $W/opt-kz 50f5c9c > $O/build-kz.txt 2>&1 || { echo "worktree add failed"; cat $O/build-kz.txt; exit 1; }
cd $W/opt-kz || exit 1; mkdir -p build-log
t0=$(date +%s); nice -n 19 make B=build-n dist > build-log/make-n.txt 2>&1
echo "opt-kz $(git rev-parse --short HEAD) build-n: make exit $? in $(( $(date +%s) - t0 )) s, warnings $(grep -ci warning build-log/make-n.txt), kernel $(wc -c < build-n/kernel.wasm) bytes, gz $(gzip -9c build-n/kernel.wasm | wc -c)"
[ -f build-n/dist/kernel.wasm ] || exit 1
[ -d build-kz ] || command cp -a build-n build-kz
gate; t0=$(date +%s)
nice -n 19 make -B B=build-kz build-kz/kernel.wasm 'CFLAGS=-Oz -ffreestanding -nostdlib -fvisibility=hidden $(WARN)' > build-log/make-kz.txt 2>&1
echo "build-kz: make exit $? in $(( $(date +%s) - t0 )) s, lines $(wc -l < build-log/make-kz.txt), warnings $(grep -ci warning build-log/make-kz.txt), kernel $(wc -c < build-kz/kernel.wasm) bytes, gz $(gzip -9c build-kz/kernel.wasm | wc -c)"
cat build-log/make-kz.txt | head -5 | cut -c1-150
command cp build-kz/kernel.wasm build-kz/dist/kernel.wasm
cmp -s build-n/initrd.tar build-kz/initrd.tar && echo "same image file on both"
cmp -s build-n/kernel.wasm build-kz/kernel.wasm && echo "WARNING: the kernels are the same file"
diff -rq build-n/dist build-kz/dist | tr '\n' ' '; echo
for b in build-n build-kz; do gate
  echo "== $b ktest: $(nice -n 19 timeout 200 node tools/run.mjs --build=$b --init=/bin/ktest 2>&1 | grep -a -i 'checks\|failed' | tail -2 | tr '\n' ' ')"
  echo "== $b sysbench through init: $(nice -n 19 timeout 90 node tools/run.mjs --build=$b --init=/bin/init '--args=/bin/sysbench --json --only getppid,stat' 2>&1 | grep -a -c '"name"') rows"
done
echo "build-kz done $(date +%H:%M:%S)"
