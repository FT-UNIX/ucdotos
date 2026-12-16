#!/bin/sh
# Pool plus smaller stacks (asked by the memory research stream, 2026-12-01). In mem-pool (handed over
# for measurement): build-pool-st256 and build-pool-st64 are copies of build-pool-mfix whose
# programs are relinked with a 256 KiB or 64 KiB stack (import-memory kept, MALLOCFIX=1).
# Then per side: memory minimums, full collections in 2000 starts (pool on), sh-tests, nettest.
R=${UC_ROOT:-$HOME/uc-os}; W=$R/.worktrees; LOCK=$R/.track/bench.lock; D=$W/opt-size/tools/bench; O=$W/opt-size/build-tmp/t2
gate() { q=0; while :; do if awk '{exit !($1<5)}' /proc/loadavg && [ ! -d $LOCK ]; then q=$((q+1)); else q=0; fi; [ $q -ge 2 ] && break; sleep 20; done; }
export TMPDIR=$W/opt-size/build-tmp SOURCE_DATE_EPOCH=1795651200
cd $W/mem-pool || exit 1
mkdir -p build-log
U='-Wl,--entry=_start -Wl,-z,stack-size=SIZE -Wl,--stack-first -Wl,--fatal-warnings -Wl,--export=__stack_pointer -Wl,--import-memory'
for s in 262144:build-pool-st256 65536:build-pool-st64; do size=${s%%:*}; b=${s#*:}
  gate
  [ -d $b ] || command cp -a build-pool-mfix $b
  find $b/bin -maxdepth 1 -type f -exec rm -f {} +
  t0=$(date +%s)
  nice -n 19 make B=$b MALLOCFIX=1 dist "ULDFLAGS=$(echo "$U" | sed s/SIZE/$size/)" > build-log/make-$b.txt 2>&1
  echo "$b: make exit $? in $(( $(date +%s) - t0 )) s, programs $(find $b/bin -maxdepth 1 -type f | wc -l) (mfix $(find build-pool-mfix/bin -maxdepth 1 -type f | wc -l)), kernel same: $(cmp -s $b/kernel.wasm build-pool-mfix/kernel.wasm && echo yes)"
done
for b in build-pool-mfix build-pool-st256 build-pool-st64; do
  echo "== $b"
  node $D/spawn/wasm-mem.mjs $b/bin/true $b/bin/sh | tr '\n' ' '; echo
  gate
  UCOS_POOL_STATS=1 nice -n 19 timeout 120 node --trace-gc tools/run.mjs --build=$b --init=/bin/init "--args=/bin/sh" "--input=seq 2000 | xargs -n 1 /bin/true\nexit\n" > $O/pst-gc-$b.txt 2>&1
  python3 -I - $O/pst-gc-$b.txt <<'PY'
import re,sys
t=open(sys.argv[1],errors='replace').read(); full=0; pause=0.0
for m in re.finditer(r'\]\s+(\d+) ms: (Incremental Mark-Compact|Mark-Compact|Scavenge)[^\n]*?MB, (?:pooled: [\d.]+ MB, )?([\d.]+) / [\d.]+ ms', t):
    if 'Mark' in m.group(2): full+=1
    pause+=float(m.group(3))
print('   2000 starts of /bin/true: full collections %d, paused %.0f ms' % (full,pause))
PY
  grep -a '\[pool\]' $O/pst-gc-$b.txt | tail -1 | cut -c1-200
  gate
  echo "   sh-tests: $(nice -n 19 timeout 300 node tools/run.mjs --build=$b --init=/bin/sh --input='sh /usr/share/tests/sh-tests.sh\nexit\n' 2>&1 | grep -a 'checks' | tail -1)"
  echo "   nettest: $(nice -n 19 timeout 300 node tools/run.mjs --build=$b --init=/bin/nettest 2>&1 | grep -a 'checks\|trap\|crash' | tail -1)"
done
echo "build-pst done $(date +%H:%M:%S)"
