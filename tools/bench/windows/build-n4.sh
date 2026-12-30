#!/bin/sh
# Build the new head of layer 3 (opt-n4, feat/system-policy 4b992e8, B=build-n), check it
# runs through init as the user and as root, then repeat the instruction count for it
# against the old head (opt-n3, 10d7c09) and main. Starts only when the laptop is plainly
# busy (three samples at load 4 or more, below 5, no lock): a quiet laptop belongs to the gate.
R=${UC_ROOT:-$HOME/uc-os}; W=$R/.worktrees; LOCK=$R/.track/bench.lock
busy() { q=0; while [ $q -lt 3 ]; do if awk '{exit !($1<5 && $1>=4)}' /proc/loadavg && [ ! -d $LOCK ]; then q=$((q+1)); else q=0; fi; sleep 20; done; }
cd $W/opt-n4 || exit 1; mkdir -p build-log; export TMPDIR=$PWD/build-log
busy; t=$(date +%s)
nice -n 19 make B=build-n dist > build-log/make.txt 2>&1
echo "opt-n4 $(git rev-parse --short HEAD): make exit $? in $(( $(date +%s) - t )) s, ended $(date +%H:%M:%S), warnings $(grep -ci warning build-log/make.txt), kernel $(wc -c < build-n/kernel.wasm 2>/dev/null) initrd $(wc -c < build-n/initrd.tar 2>/dev/null)"
grep -i "error" build-log/make.txt | head -3 | cut -c1-200
[ -f build-n/kernel.wasm ] || exit 1
for a in "/bin/sysbench --json --only getppid,spawn_sh" "--root /bin/sysbench --json --only getppid,spawn_sh"; do
  until awk '{exit !($1<5)}' /proc/loadavg && [ ! -d $LOCK ]; do sleep 20; done
  echo "through init ($a): $(nice -n 19 timeout 90 node tools/run.mjs --build=build-n --init=/bin/init "--args=$a" 2>&1 | grep -a '"name"\|init:\|rror' | cut -c1-70 | tr '\n' ' ')"
done
LOW=3.5 SIDES="main:opt-n0: k3r:opt-n3:--root k3u:opt-n3: k4r:opt-n4:--root k4u:opt-n4:" sh $W/opt-size/tools/bench/spawn/icount-spawn.sh run 4 $W/opt-size/build-tmp/t2/icount-spawn-3.txt
node $W/opt-size/tools/bench/spawn/icount-table.mjs $W/opt-size/build-tmp/t2/icount-spawn-3.txt
echo "build-n4 done $(date +%H:%M:%S)"
