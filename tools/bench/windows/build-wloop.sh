#!/bin/sh
# Instructions per write of 64 bytes to /dev/null on layer 2 and layer 3 (the row sysbench
# calls "write"), with getppid as the row that should not move. New trees so the gate's
# trees stay as they are: opt-c2 (932e436) and opt-c3 (4b992e8), each with
# tools/bench/spawn/wloop.c copied to bin/wloop.c, B=build-n. Load 3 to 5, no quiet lock.
R=${UC_ROOT:-$HOME/uc-os}; W=$R/.worktrees; LOCK=$R/.track/bench.lock; D=$W/opt-size/tools/bench; O=$W/opt-size/build-tmp/t2
gate() { q=0; while :; do if awk '{exit !($1<5 && $1>=3)}' /proc/loadavg && [ ! -d $LOCK ]; then q=$((q+1)); else q=0; fi; [ $q -ge 2 ] && break; sleep 20; done; }
export TMPDIR=$W/opt-size/build-tmp
for p in opt-c2:932e436:opt-n2 opt-c3:4b992e8:opt-n4; do t=${p%%:*}; r=${p#*:}; c=${r%%:*}; g=${r#*:}
  gate
  [ -d $W/$t ] || git -C $R worktree add --detach $W/$t $c > $O/build-wloop-$t.txt 2>&1 || { echo "worktree add failed for $t"; cat $O/build-wloop-$t.txt; exit 1; }
  cd $W/$t || exit 1; mkdir -p build-log; cp $D/spawn/wloop.c bin/wloop.c
  t0=$(date +%s)
  nice -n 19 make B=build-n > build-log/make.txt 2>&1
  echo "$t $(git rev-parse --short HEAD): make exit $? in $(( $(date +%s) - t0 )) s, ended $(date +%H:%M:%S), warnings $(grep -ci warning build-log/make.txt), kernel $(wc -c < build-n/kernel.wasm 2>/dev/null) bytes, untracked: $(git status --short | tr '\n' ' ')"
  [ -f build-n/bin/wloop ] || { echo "no wloop in $t"; grep -i "error" build-log/make.txt | head -3 | cut -c1-200; exit 1; }
  cmp -s build-n/kernel.wasm $W/$g/build-n/kernel.wasm && echo "$t: kernel is byte for byte the gate tree's ($g)" || echo "$t: kernel DIFFERS from $g's"
  echo "$t: /bin/wloop $(wc -c < build-n/bin/wloop) bytes sha256 $(sha256sum build-n/bin/wloop | cut -c1-16)"
done
LOW=3 SIDES="k2:opt-c2: ctl:opt-c2: k3r:opt-c3:--root k3u:opt-c3:" sh $D/spawn/icount-spawn.sh wloop 4 $O/icount-wloop-layers.txt
node $D/spawn/icount-table.mjs $O/icount-wloop-layers.txt
echo "runs that did not report: $(grep -c -v 'reported 1$' $O/icount-wloop-layers.txt)"
echo "build-wloop done $(date +%H:%M:%S), load $(cut -d' ' -f1-3 /proc/loadavg)"
