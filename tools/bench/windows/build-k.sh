#!/bin/sh
# Build the four trees of the deciding kernel layer gate (main 7391d56 and the three layers
# from refs/cloud/feat/*), one after another, B=build-k. Each step waits while the quiet lock
# exists or the load is 5 or more. Then one run of sysbench through init on each, as a check.
W=${UC_ROOT:-$HOME/uc-os}/.worktrees; LOCK=${UC_ROOT:-$HOME/uc-os}/.track/bench.lock
gate() { until awk '{exit !($1<5)}' /proc/loadavg && [ ! -d $LOCK ]; do sleep 15; done; }
for k in 0 1 2 3; do
  cd $W/opt-k$k || exit 1; mkdir -p build-log; export TMPDIR=$PWD/build-log
  gate; t=$(date +%s)
  nice -n 19 make B=build-k dist > build-log/make.txt 2>&1
  echo "opt-k$k $(git rev-parse --short HEAD): make exit $? in $(( $(date +%s) - t )) s, ended $(date +%H:%M:%S), warnings $(grep -ci warning build-log/make.txt), kernel $(wc -c < build-k/kernel.wasm 2>/dev/null) initrd $(wc -c < build-k/initrd.tar 2>/dev/null)"
  grep -i "error" build-log/make.txt | head -3 | cut -c1-200
done
for k in 0 1 2 3; do cd $W/opt-k$k; export TMPDIR=$PWD/build-log; gate
  echo "opt-k$k through init: $(nice -n 19 timeout 90 node tools/run.mjs --build=build-k --init=/bin/init '--args=/bin/sysbench --json --only getppid,spawn_sh' 2>&1 | grep -a '"name"\|init:\|rror' | cut -c1-70 | tr '\n' ' ')"
done
cd $W/opt-k3; echo "opt-k3 as root: $(nice -n 19 timeout 90 node tools/run.mjs --build=build-k --init=/bin/init '--args=--root /bin/sysbench --json --only getppid,spawn_sh' 2>&1 | grep -a '"name"\|init:\|rror' | cut -c1-70 | tr '\n' ' ')"
echo "build-k done $(date +%H:%M:%S)"
