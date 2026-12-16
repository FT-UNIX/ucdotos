#!/bin/sh
# the development stream's candidate "vfs_may kept out of line" (integ-in/walk-cold.diff, kernel/vfs.c only)
# against main 9e67d80. Trees: opt-w0 (main) and opt-w1 (main plus the diff), B=build-n.
# opt-w0 is built whole; opt-w1 gets a copy of that build and make rebuilds what the diff
# touches, so both sides run the same image. Then: instructions per million stat and
# open+close calls, as the user and as root. Builds and runs wait for load 3 to 5 and no
# quiet lock (a quiet laptop belongs to the timed windows).
R=${UC_ROOT:-$HOME/uc-os}; W=$R/.worktrees; LOCK=$R/.track/bench.lock; D=$W/opt-size/tools/bench; O=$W/opt-size/build-tmp/t2
gate() { q=0; while :; do if awk '{exit !($1<5 && $1>=3)}' /proc/loadavg && [ ! -d $LOCK ]; then q=$((q+1)); else q=0; fi; [ $q -ge 2 ] && break; sleep 20; done; }
export TMPDIR=$W/opt-size/build-tmp
gate
for t in opt-w0 opt-w1; do
  [ -d $W/$t ] || git -C $R worktree add --detach $W/$t 9e67d80 > $O/build-walk-$t.txt 2>&1 || { echo "worktree add failed for $t"; cat $O/build-walk-$t.txt; exit 1; }
  mkdir -p $W/$t/build-log
done
cd $W/opt-w0 || exit 1
t0=$(date +%s)
nice -n 19 make B=build-n > build-log/make.txt 2>&1
echo "opt-w0 $(git rev-parse --short HEAD): make exit $? in $(( $(date +%s) - t0 )) s, ended $(date +%H:%M:%S), warnings $(grep -ci warning build-log/make.txt), kernel $(wc -c < build-n/kernel.wasm 2>/dev/null) bytes, image $(wc -c < build-n/initrd.tar 2>/dev/null) bytes"
[ -f build-n/kernel.wasm ] || { grep -i error build-log/make.txt | head -3 | cut -c1-200; exit 1; }
cd $W/opt-w1 || exit 1
[ -d build-n ] || cp -a $W/opt-w0/build-n build-n
git apply $W/integ-in/walk-cold.diff 2> build-log/apply.txt || { echo "the diff did not apply: $(head -2 build-log/apply.txt)"; exit 1; }
cp $W/integ-in/walk-cold.diff build-log/walk-cold.diff
echo "opt-w1: changed against HEAD: $(git status --short | tr '\n' ' '), $(git diff --stat | tail -1), diff sha256 $(sha256sum build-log/walk-cold.diff | cut -c1-16)"
gate; t0=$(date +%s)
nice -n 19 make B=build-n > build-log/make.txt 2>&1
echo "opt-w1: make exit $? in $(( $(date +%s) - t0 )) s, ended $(date +%H:%M:%S), warnings $(grep -ci warning build-log/make.txt), lines of make output $(wc -l < build-log/make.txt), kernel $(wc -c < build-n/kernel.wasm) bytes"
head -12 build-log/make.txt | cut -c1-120
cmp $W/opt-w0/build-n/initrd.tar build-n/initrd.tar && echo "same image on both sides: sha256 $(sha256sum build-n/initrd.tar | cut -c1-16)"
cmp -s $W/opt-w0/build-n/kernel.wasm build-n/kernel.wasm && echo "WARNING: the two kernels are the same file content"
for t in opt-w0 opt-w1; do for a in "/bin/sysbench --json --only getppid,stat" "--root /bin/sysbench --json --only getppid,stat"; do
  gate
  echo "$t through init ($a): $(cd $W/$t && nice -n 19 timeout 90 node tools/run.mjs --build=build-n --init=/bin/init "--args=$a" 2>&1 | grep -a '"name"\|init:\|rror' | cut -c1-60 | tr '\n' ' ')"
done; done
LOW=3 SIDES="main:opt-w0: ctl:opt-w0: cand:opt-w1:" sh $D/spawn/icount-spawn.sh fs 4 $O/icount-fs-walk-user.txt
echo "=== as the user"; node $D/spawn/icount-table.mjs $O/icount-fs-walk-user.txt
LOW=3 SIDES="main:opt-w0:--root ctl:opt-w0:--root cand:opt-w1:--root" sh $D/spawn/icount-spawn.sh fs 4 $O/icount-fs-walk-root.txt
echo "=== as root"; node $D/spawn/icount-table.mjs $O/icount-fs-walk-root.txt
echo "runs where not every loop reported: $(cat $O/icount-fs-walk-user.txt $O/icount-fs-walk-root.txt | grep -c -v -E 'loops 1 of 1$|loops 3 of 3$')"
echo "build-walk done $(date +%H:%M:%S), load $(cut -d' ' -f1-3 /proc/loadavg)"
