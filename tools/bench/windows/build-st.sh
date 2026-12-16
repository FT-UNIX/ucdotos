#!/bin/sh
# Programs' stack size against main 50f5c9c (asked by the development stream, 2026-11-29). In opt-kz:
# build-st256 and build-st64 are copies of build-s0 (main plus my shbench) whose programs are
# all relinked with ULDFLAGS -z stack-size=262144 or 65536 (make's command line; the program
# files of the copy are removed first so make relinks every one). Kernel and libc untouched.
# Then per side: /bin/true's memory, full collections on the xargs run, the suites of
# tools/test.sh, and lx's benchmark as a smoke check. Load below 5, no lock.
R=${UC_ROOT:-$HOME/uc-os}; W=$R/.worktrees; LOCK=$R/.track/bench.lock; D=$W/opt-size/tools/bench; O=$W/opt-size/build-tmp/t2
gate() { q=0; while :; do if awk '{exit !($1<5)}' /proc/loadavg && [ ! -d $LOCK ]; then q=$((q+1)); else q=0; fi; [ $q -ge 2 ] && break; sleep 20; done; }
export TMPDIR=$W/opt-size/build-tmp SOURCE_DATE_EPOCH=1795651200
cd $W/opt-kz || exit 1
U='-Wl,--entry=_start -Wl,-z,stack-size=SIZE -Wl,--stack-first -Wl,--fatal-warnings -Wl,--export=__stack_pointer'
for s in 262144:build-st256 65536:build-st64; do size=${s%%:*}; b=${s#*:}
  gate
  [ -d $b ] || command cp -a build-s0 $b
  find $b/bin -maxdepth 1 -type f -exec rm -f {} +
  t0=$(date +%s)
  nice -n 19 make B=$b dist "ULDFLAGS=$(echo "$U" | sed s/SIZE/$size/)" > build-log/make-$b.txt 2>&1
  echo "$b: make exit $? in $(( $(date +%s) - t0 )) s, warnings $(grep -ci warning build-log/make-$b.txt), programs $(find $b/bin -maxdepth 1 -type f | wc -l) (build-s0 $(find build-s0/bin -maxdepth 1 -type f | wc -l)), kernel same: $(cmp -s $b/kernel.wasm build-n/kernel.wasm && echo yes)"
done
for b in build-s0 build-st256 build-st64; do
  echo "== $b"
  node $D/spawn/wasm-mem.mjs $b/bin/true $b/bin/sh $b/bin/lx | tr '\n' ' '; echo
  gate
  nice -n 19 timeout 120 node --trace-gc tools/run.mjs --build=$b --init=/bin/init "--args=/bin/sh" "--input=seq 2000 | xargs -n 1 /bin/true\nexit\n" > $O/st-gc-$b.txt 2>&1
  python3 -I - $O/st-gc-$b.txt <<'PY'
import re,sys
t=open(sys.argv[1],errors='replace').read(); full=0; pause=0.0; steps=0.0; last=0
for m in re.finditer(r'\]\s+(\d+) ms: (Incremental Mark-Compact|Mark-Compact|Scavenge)[^\n]*?MB, (?:pooled: [\d.]+ MB, )?([\d.]+) / [\d.]+ ms(?: \(\+ ([\d.]+) ms in \d+ steps)?', t):
    if 'Mark' in m.group(2): full+=1
    pause+=float(m.group(3)); steps+=float(m.group(4) or 0); last=int(m.group(1))
print('   2000 starts of /bin/true: full collections %d, paused %.0f ms, marking steps %.0f ms, last at %d ms' % (full,pause,steps,last))
PY
  gate
  nice -n 19 timeout 900 sh tools/test.sh $b > $O/st-test-$b.txt 2>&1; echo "   suites: exit $?"; grep -a -i "passed\|failed\|checks\|FAIL" $O/st-test-$b.txt | grep -v "^PASS" | tail -14 | cut -c1-160
  gate
  echo "   lx fib: $(nice -n 19 timeout 120 node tools/run.mjs --build=$b --init=/bin/lx --args='/lx/bench fib 1' 2>&1 | tail -2 | tr '\n' ' ' | cut -c1-160)"
done
echo "build-st done $(date +%H:%M:%S)"
