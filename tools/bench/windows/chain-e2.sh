#!/bin/sh
# The engines repeats c and d again, WITHOUT this session's lock: sys.mjs and prim.mjs take
# the quiet lock themselves and wait under it for load below 3 (opt-engines common.mjs,
# quiet()). chain-e.sh held the lock around them, so each waited for it until killed
# (2026-11-29 07:33 to 08:18). A probe at 08:21: one round of nine engine sides in 13 s, so
# 8 runs take about 2 minutes. Each command is stopped at 10 minutes (the tool releases the
# lock on SIGTERM). Gaps of 2 minutes between commands.
E=${UC_ROOT:-$HOME/uc-os}/.worktrees/opt-engines; O=${UC_ROOT:-$HOME/uc-os}/.worktrees/opt-size/build-tmp/t2
cd $E || exit 1; export TMPDIR=$E/build-tmp
S="nice -n 19 timeout 600 node tools/bench/engines/sys.mjs"
LX="--tree=${UC_ROOT:-$HOME/uc-os}/.worktrees/opt-lx --build=build-optlx --prog=/bin/lx --lines --runs=8"
LXE='node,node,node+ib,chromium,chromium+nosandbox,node@build-optlx-nojt,node+ib@build-optlx-nojt,chromium@build-optlx-nojt,chromium+nosandbox@build-optlx-nojt'
for k in fib sieve sort; do
  echo "eng-c-$k start $(date +%H:%M:%S) load $(cut -d' ' -f1 /proc/loadavg)"
  $S $LX "--args=/lx/bench $k 3" "--engines=$LXE" --json=$O/eng-c-$k.json > $O/eng-c-$k.txt 2> $O/eng-c-$k.err
  echo "eng-c-$k exit $? $(date +%H:%M:%S)"; sleep 120
done
echo "eng-d start $(date +%H:%M:%S) load $(cut -d' ' -f1 /proc/loadavg)"
nice -n 19 timeout 600 node tools/bench/engines/prim.mjs --batch-ms=20 --batches=5 --modes=jspi --runs=8 '--engines=node,node+v8=--wasm-enforce-bounds-checks,chromium,chromium+v8=--wasm-enforce-bounds-checks' '--only=load i32, memory 0$|store i32, memory 0$|load i32, address|load i32, memory 1' --json=$O/eng-d.json > $O/eng-d.txt 2> $O/eng-d.err
echo "eng-d exit $? $(date +%H:%M:%S)"
echo "chain-e2 done $(date +%H:%M:%S)"
