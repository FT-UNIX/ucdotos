#!/bin/sh
# sh alone with -fno-jump-tables on main 50f5c9c (asked by the development stream, 2026-11-29). In opt-kz:
# bin/shbench.c added (untracked; tools/bench/spawn/shbench.c). build-s0 = build-n plus shbench
# (image remade); build-sj = build-s0 with only bin/sh rebuilt with -fno-jump-tables, image
# remade. The two images differ in /bin/sh only. Load below 5, no lock.
R=${UC_ROOT:-$HOME/uc-os}; W=$R/.worktrees; LOCK=$R/.track/bench.lock
gate() { q=0; while :; do if awk '{exit !($1<5)}' /proc/loadavg && [ ! -d $LOCK ]; then q=$((q+1)); else q=0; fi; [ $q -ge 2 ] && break; sleep 20; done; }
export TMPDIR=$W/opt-size/build-tmp SOURCE_DATE_EPOCH=1795651200
cd $W/opt-kz || exit 1
command cp $W/opt-size/tools/bench/spawn/shbench.c bin/shbench.c
gate
[ -d build-s0 ] || command cp -a build-n build-s0
nice -n 19 make B=build-s0 dist > build-log/make-s0.txt 2>&1
echo "build-s0: make exit $?, lines $(wc -l < build-log/make-s0.txt), warnings $(grep -ci warning build-log/make-s0.txt): $(grep -v '^ *$' build-log/make-s0.txt | tr '\n' ' ' | cut -c1-200)"
[ -f build-s0/bin/shbench ] || exit 1
gate
[ -d build-sj ] || command cp -a build-s0 build-sj
rm -f build-sj/bin/sh
nice -n 19 make B=build-sj build-sj/bin/sh 'UCFLAGS=-O2 -fno-jump-tables -ffreestanding -nostdlib -fvisibility=hidden $(WARN) -Ilibc/include -Ilibgfx -Ilibui -Ilibclip -Ilibuconf -Ilibarc' > build-log/make-sj.txt 2>&1
echo "build-sj sh: make exit $?, warnings $(grep -ci warning build-log/make-sj.txt): $(tr '\n' ' ' < build-log/make-sj.txt | cut -c1-200)"
nice -n 19 make B=build-sj dist > build-log/make-sj2.txt 2>&1
echo "build-sj dist: make exit $?: $(grep -v '^ *$' build-log/make-sj2.txt | tr '\n' ' ' | cut -c1-200)"
for b in build-s0 build-sj; do echo "$b: sh $(wc -c < $b/bin/sh) bytes, br_table $(llvm-objdump -d $b/bin/sh 2>/dev/null | grep -c br_table); kernel same as build-n: $(cmp -s $b/kernel.wasm build-n/kernel.wasm && echo yes)"; done
python3 -I - <<'PY'
import tarfile, hashlib
def idx(p):
    with tarfile.open(p) as t: return {m.name: hashlib.sha256(t.extractfile(m).read()).hexdigest() for m in t if m.isfile()}
a=idx('build-s0/initrd.tar'); b=idx('build-sj/initrd.tar')
print('image members that differ:', [n for n in a if a.get(n)!=b.get(n)], 'names equal:', a.keys()==b.keys())
PY
for b in build-s0 build-sj; do gate
  echo "$b shbench: $(nice -n 19 timeout 120 node tools/run.mjs --build=$b --init=/bin/shbench --args=1 2>&1 | grep -a results | cut -c1-200)"
done
