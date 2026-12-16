#!/bin/sh
# Before and after for the host change "the event loop gets a turn at least every 8 ms"
# (the development stream's worktree fix-turn, boot/host.mjs only, on main bb47692).
#   before: opt-n4 (4b992e8; against bb47692 it differs only in docs and
#           tools/worker-proto/yield-cc.sh, so its boot/, kernel and image are main's)
#   after:  opt-t1, a new worktree on bb47692 with fix-turn's boot/host.mjs, and build-n
#           copied from opt-n4 (same kernel and image, byte for byte), dist/host.mjs replaced
# Sets the trees up, tries each measuring script once on each side, then takes the instruction
# counts (process starts and a pipe workload). No timing here: that is plan-t1..t3 under the lock.
# Everything waits for load below 5 and no quiet lock; the runs also wait while the load is
# below 3 (a quiet laptop belongs to the timed windows).
R=${UC_ROOT:-$HOME/uc-os}; W=$R/.worktrees; LOCK=$R/.track/bench.lock; D=$W/opt-size/tools/bench; O=$W/opt-size/build-tmp/t2
gate() { q=0; while :; do if awk -v lo=${1:-0} '{exit !($1<5 && $1>=lo)}' /proc/loadavg && [ ! -d $LOCK ]; then q=$((q+1)); else q=0; fi; [ $q -ge 2 ] && break; sleep 20; done; }
# Usage: prep-turn.sh setup   trees and one trial of each script per side (short)
#        prep-turn.sh counts  the instruction counts (long; stands back while the load is below 3)
export TMPDIR=$W/opt-size/build-tmp
if [ "$1" = setup ]; then
gate 0
echo "setup starts $(date +%H:%M:%S), load $(cut -d' ' -f1-3 /proc/loadavg)"
if [ ! -d $W/opt-t1 ]; then git -C $R worktree add --detach $W/opt-t1 bb47692 > $O/prep-turn-worktree.txt 2>&1 || { echo "worktree add failed"; cat $O/prep-turn-worktree.txt; exit 1; }; fi
cd $W/opt-t1 || exit 1
mkdir -p build-log build-n; export TMPDIR=$PWD/build-log
git -C $R show 59c43a0:boot/host.mjs > boot/host.mjs # the fix as committed (pull request #47)
git diff > build-log/turn-host.diff
echo "after side: HEAD $(git rev-parse --short HEAD), boot/host.mjs blob $(git hash-object boot/host.mjs | cut -c1-7) (59c43a0 has $(git -C $R rev-parse 59c43a0:boot/host.mjs | cut -c1-7)), sha256 $(sha256sum boot/host.mjs | cut -c1-16), $(git diff --stat | tail -1)"
echo "after side, files changed against HEAD: $(git status --short | tr '\n' ' ')"
echo "before side: HEAD $(git -C $W/opt-n4 rev-parse --short HEAD), changed files $(git -C $W/opt-n4 status --short | wc -l), against bb47692 outside docs: $(git -C $W/opt-n4 diff --stat bb47692 -- . ':!docs' | tr '\n' ' ')"
for f in kernel.wasm initrd.tar initrd.tar.gz; do cp $W/opt-n4/build-n/$f build-n/$f; done
cp -r $W/opt-n4/build-n/files $W/opt-n4/build-n/dist build-n/
cp boot/host.mjs build-n/dist/host.mjs
cmp $W/opt-n4/boot/host.mjs $W/opt-n4/build-n/dist/host.mjs && cmp $W/opt-n4/build-n/kernel.wasm $W/opt-n4/build-n/dist/kernel.wasm && cmp $W/opt-n4/build-n/initrd.tar $W/opt-n4/build-n/dist/initrd.tar && echo "before: dist holds the tree's host and the build's kernel and image"
for f in index.html page.mjs audio.mjs audio-worklet.js hostnet.mjs keys.mjs store.mjs; do cmp $W/opt-n4/boot/$f $W/opt-n4/build-n/dist/$f || echo "before: dist/$f is not the tree's"; done
echo "dist, before against after: $(diff -rq $W/opt-n4/build-n/dist build-n/dist | tr '\n' ' ')"
echo "kernel $(wc -c < build-n/kernel.wasm) bytes sha256 $(sha256sum build-n/kernel.wasm | cut -c1-16), image $(wc -c < build-n/initrd.tar) bytes sha256 $(sha256sum build-n/initrd.tar | cut -c1-16)"
for tree in opt-n4 opt-t1; do
  gate 0
  echo "== $tree, flood under Node (term as pid 1), $(date +%H:%M:%S) load $(cut -d' ' -f1 /proc/loadavg)"
  ( cd $W/$tree && nice -n 19 timeout 120 node tools/shot.mjs --build=build-n --init=/bin/term --size=1280x720 --quiet --script=$D/turn/flood-node.mjs 2>&1 | tail -4 | cut -c1-400 )
  gate 0
  echo "== $tree, flood in Chromium (desktop), $(date +%H:%M:%S) load $(cut -d' ' -f1 /proc/loadavg)"
  ( cd $W/$tree && nice -n 19 timeout 120 node tools/browser.mjs --build=build-n "--query=scale=1&stats" --script=$D/turn/flood-browser.mjs 2>&1 | grep -v '^\[browser\]' | tail -4 | cut -c1-900 )
done
echo "setup done $(date +%H:%M:%S), load $(cut -d' ' -f1-3 /proc/loadavg)"
exit 0
fi
[ "$1" = counts ] || { echo "usage: prep-turn.sh setup|counts"; exit 2; }
[ -f $W/opt-t1/build-n/kernel.wasm ] || { echo "opt-t1 is not set up"; exit 1; }
S="before:opt-n4: ctl:opt-n4: after:opt-t1:"
LOW=3 SIDES="$S" sh $D/spawn/icount-spawn.sh run 4 $O/icount-turn-spawn.txt
node $D/spawn/icount-table.mjs $O/icount-turn-spawn.txt
LOW=3 SIDES="$S" sh $D/spawn/icount-spawn.sh pipe 4 $O/icount-turn-pipe.txt
node $D/spawn/icount-table.mjs $O/icount-turn-pipe.txt
echo "runs whose byte count was not printed: $(grep -c -v 'counted 1$' $O/icount-turn-pipe.txt)"
echo "prep-turn done $(date +%H:%M:%S), load $(cut -d' ' -f1-3 /proc/loadavg)"
