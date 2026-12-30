#!/bin/sh
# Instructions per call on the current copy shim (p) and the checking shim (c), base 6f121c3:
# write to /dev/null (no copy), getppid, a pipe round trip (copy in and out), read from
# /dev/zero (copy out). New tree opt-vw (6f121c3 plus bin/wloop.c, B=build-n, built with the
# SOURCE_DATE_EPOCH the measured builds used); p = that tree with the measured p kernel if
# the rebuilt one is not the same file; c = a light copy in opt-vw/build-vc: boot/ and tools/
# of opt-var/build-v/c, the measured c kernel, the new image. The measured builds are only read.
R=${UC_ROOT:-$HOME/uc-os}; W=$R/.worktrees; LOCK=$R/.track/bench.lock; D=$W/opt-size/tools/bench; O=$W/opt-size/build-tmp/t2
gate() { q=0; while :; do if awk '{exit !($1<5 && $1>=3)}' /proc/loadavg && [ ! -d $LOCK ]; then q=$((q+1)); else q=0; fi; [ $q -ge 2 ] && break; sleep 20; done; }
export TMPDIR=$W/opt-size/build-tmp SOURCE_DATE_EPOCH=1795651200
gate
[ -d $W/opt-vw ] || git -C $R worktree add --detach $W/opt-vw 6f121c3 > $O/build-vw.txt 2>&1 || { echo "worktree add failed"; cat $O/build-vw.txt; exit 1; }
cd $W/opt-vw || exit 1; mkdir -p build-log; cp $D/spawn/wloop.c bin/wloop.c
t0=$(date +%s)
nice -n 19 make B=build-n > build-log/make.txt 2>&1
echo "opt-vw $(git rev-parse --short HEAD): make exit $? in $(( $(date +%s) - t0 )) s, ended $(date +%H:%M:%S), warnings $(grep -ci warning build-log/make.txt), kernel $(wc -c < build-n/kernel.wasm 2>/dev/null) bytes, untracked: $(git status --short | tr '\n' ' ')"
[ -f build-n/bin/wloop ] || { echo "no wloop"; grep -i "error" build-log/make.txt | head -3 | cut -c1-200; exit 1; }
if cmp -s build-n/kernel.wasm $W/opt-var/build-b/kernel.wasm; then echo "p: the rebuilt kernel is byte for byte the measured p kernel"; else echo "p: rebuilt kernel differs from the measured one; the measured p kernel is copied in"; cp $W/opt-var/build-b/kernel.wasm build-n/kernel.wasm; fi
cmp -s boot/host.mjs $W/opt-var/boot/host.mjs && echo "p: boot/host.mjs is the measured one"
mkdir -p build-vc/build-n
cp -r $W/opt-var/build-v/c/boot $W/opt-var/build-v/c/tools build-vc/
cp $W/opt-var/build-v/c/build-b/kernel.wasm build-vc/build-n/kernel.wasm
cp build-n/initrd.tar build-vc/build-n/initrd.tar
[ -d build-n/files ] && cp -r build-n/files build-vc/build-n/
echo "c: kernel $(wc -c < build-vc/build-n/kernel.wasm) bytes (measured c kernel: $(cmp -s build-vc/build-n/kernel.wasm $W/opt-var/build-v/c/build-b/kernel.wasm && echo same file content)), host.mjs differs from p's in $(diff boot/host.mjs build-vc/boot/host.mjs | grep -c '^[<>]') lines; same image on both: $(cmp -s build-n/initrd.tar build-vc/build-n/initrd.tar && echo yes)"
for t in opt-vw opt-vw/build-vc; do gate
  echo "$t: $(nice -n 19 timeout 90 node $W/$t/tools/run.mjs --build=build-n --init=/bin/init "--args=/bin/sh" "--input=wloop 1\nwloop 1 pipe\nwloop 1 zero\nwloop 1 getppid\nexit\n" 2>&1 | grep -a '^wloop' | tr '\n' ';')"
done
ROWS="write getppid pipe zero" LOW=3 SIDES="p:opt-vw: ctl:opt-vw: c:opt-vw/build-vc:" sh $D/spawn/icount-spawn.sh wloop 4 $O/icount-wloop-shim.txt
node $D/spawn/icount-table.mjs $O/icount-wloop-shim.txt
echo "runs that did not report: $(grep -c -v 'reported 1$' $O/icount-wloop-shim.txt)"
echo "build-vw done $(date +%H:%M:%S), load $(cut -d' ' -f1-3 /proc/loadavg)"
