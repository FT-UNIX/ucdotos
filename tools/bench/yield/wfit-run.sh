#!/bin/sh
# wfit micro rows on opt-wfit/build-o (main 28d5f5c + wfit): 3 Node runs and 3 Chromium runs, under the lock below load 3, through job.
W=${UC_ROOT:-$HOME/uc-os}/.worktrees; LOCK=${UC_ROOT:-$HOME/uc-os}/.track/bench.lock; O=$W/opt-size/build-tmp/t2/wfit; mkdir -p $O
export TMPDIR=$W/opt-size/build-tmp
n=0; while [ "$(cut -d. -f1 /proc/loadavg)" -ge 3 ] || ! mkdir $LOCK 2>/dev/null; do n=$((n+1)); [ $n -gt 1440 ] && { echo "no quiet moment"; exit 2; }; sleep 30; done
echo "the optimization stream wfit $(date +%H:%M:%S)" > $LOCK/owner
cd $W/opt-wfit
for r in 1 2 3; do
  timeout 300 job -- nice -n 19 node tools/run.mjs --build=build-o --init=/bin/wfit > $O/node-$r.txt 2>&1; echo "node $r exit $? load $(cut -d' ' -f1 /proc/loadavg)"
  timeout 400 job -- nice -n 19 node tools/browser.mjs --build=build-o --out=$O/shots --query='scale=1&nostore' --script=$W/opt-size/build-tmp/scripts/wfit-br.mjs > $O/chr-$r.txt 2>&1; echo "chromium $r exit $?"
done
rm -f $LOCK/owner; rmdir $LOCK
