#!/bin/sh
# the development stream's second variant (integ-in/walk-cold-2.diff, cumulative against main 9e67d80:
# kernel/vfs.c and kernel/fs_sys.c). Tree opt-w2, B=build-n, as opt-w1 was made: a copy of
# opt-w0's build, then make rebuilds what the diff touches. Then the count of stat and
# open+close with main, main again, variant 1 (opt-w1) and variant 2, as the user and as root.
# NOT to be started before the development stream says the variant is green.
R=${UC_ROOT:-$HOME/uc-os}; W=$R/.worktrees; LOCK=$R/.track/bench.lock; D=$W/opt-size/tools/bench; O=$W/opt-size/build-tmp/t2
gate() { q=0; while :; do if awk '{exit !($1<5 && $1>=3)}' /proc/loadavg && [ ! -d $LOCK ]; then q=$((q+1)); else q=0; fi; [ $q -ge 2 ] && break; sleep 20; done; }
export TMPDIR=$W/opt-size/build-tmp
gate
[ -d $W/opt-w2 ] || git -C $R worktree add --detach $W/opt-w2 9e67d80 > $O/build-walk-opt-w2.txt 2>&1 || { echo "worktree add failed"; cat $O/build-walk-opt-w2.txt; exit 1; }
cd $W/opt-w2 || exit 1; mkdir -p build-log
[ -d build-n ] || cp -a $W/opt-w0/build-n build-n
git apply $W/integ-in/walk-cold-2.diff 2> build-log/apply.txt || { echo "the diff did not apply: $(head -2 build-log/apply.txt)"; exit 1; }
cp $W/integ-in/walk-cold-2.diff build-log/walk-cold-2.diff
echo "opt-w2: changed against HEAD: $(git status --short | tr '\n' ' '), $(git diff --stat | tail -1), diff sha256 $(sha256sum build-log/walk-cold-2.diff | cut -c1-16)"
gate; t0=$(date +%s)
nice -n 19 make B=build-n > build-log/make.txt 2>&1
echo "opt-w2: make exit $? in $(( $(date +%s) - t0 )) s, ended $(date +%H:%M:%S), warnings $(grep -ci warning build-log/make.txt), kernel $(wc -c < build-n/kernel.wasm) bytes"
head -6 build-log/make.txt | cut -c1-120
cmp $W/opt-w0/build-n/initrd.tar build-n/initrd.tar && echo "same image as main's: sha256 $(sha256sum build-n/initrd.tar | cut -c1-16)"
for a in "/bin/sysbench --json --only getppid,stat" "--root /bin/sysbench --json --only getppid,stat"; do
  gate
  echo "opt-w2 through init ($a): $(nice -n 19 timeout 90 node tools/run.mjs --build=build-n --init=/bin/init "--args=$a" 2>&1 | grep -a '"name"\|init:\|rror' | cut -c1-60 | tr '\n' ' ')"
done
LOW=3 SIDES="main:opt-w0: ctl:opt-w0: v1:opt-w1: v2:opt-w2:" sh $D/spawn/icount-spawn.sh fs 4 $O/icount-fs-walk2-user.txt
echo "=== as the user"; node $D/spawn/icount-table.mjs $O/icount-fs-walk2-user.txt
LOW=3 SIDES="main:opt-w0:--root ctl:opt-w0:--root v1:opt-w1:--root v2:opt-w2:--root" sh $D/spawn/icount-spawn.sh fs 4 $O/icount-fs-walk2-root.txt
echo "=== as root"; node $D/spawn/icount-table.mjs $O/icount-fs-walk2-root.txt
echo "runs where not every loop reported: $(cat $O/icount-fs-walk2-user.txt $O/icount-fs-walk2-root.txt | grep -c -v -E 'loops 1 of 1$|loops 3 of 3$')"
echo "build-walk2 done $(date +%H:%M:%S), load $(cut -d' ' -f1-3 /proc/loadavg)"
