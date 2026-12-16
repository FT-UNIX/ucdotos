#!/bin/sh
# Sound suite failure rate on the yield variants: 30 rounds of tools/tests/audio.mjs on fix, sy, h0 (rotating order), output kept. Each round holds the bench lock (load below 5), through job.
W=${UC_ROOT:-$HOME/uc-os}/.worktrees; LOCK=${UC_ROOT:-$HOME/uc-os}/.track/bench.lock; O=$W/opt-size/build-tmp/t2/snd; mkdir -p $O
for r in $(seq 1 30); do
  n=0; while [ "$(cut -d. -f1 /proc/loadavg)" -ge 5 ] || ! mkdir $LOCK 2>/dev/null; do n=$((n+1)); [ $n -gt 1440 ] && { echo "no chance"; exit 2; }; sleep 30; done
  echo "the optimization stream snd $r $(date +%H:%M:%S)" > $LOCK/owner
  case $((r % 3)) in 0) L="fx74 fxsy fxh0";; 1) L="fxsy fxh0 fx74";; 2) L="fxh0 fx74 fxsy";; esac
  for v in $L; do
    (cd $W/opt-$v && timeout 200 job -- nice -n 19 node tools/tests/audio.mjs --build=build-o > $O/$v-$r.txt 2>&1)
    echo "$r $v exit $? load $(cut -d' ' -f1 /proc/loadavg) $(grep -E 'checks' $O/$v-$r.txt | tail -1)"
  done
  rm -f $LOCK/owner; rmdir $LOCK; sleep 5
done
