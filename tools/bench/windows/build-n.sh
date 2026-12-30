#!/bin/sh
# Wait until the three kernel layer branches on origin sit on main 1a934da, make this
# session's worktrees opt-n0 (main) and opt-n1..3 (the branch heads), build them (B=build-n),
# and run sysbench once through init on each as a check. Builds wait while the quiet lock
# exists or the load is 5 or more.
R=${UC_ROOT:-$HOME/uc-os}; W=$R/.worktrees; LOCK=$R/.track/bench.lock; MAIN=1a934da
gate() { until awk '{exit !($1<5)}' /proc/loadavg && [ ! -d $LOCK ]; do sleep 15; done; }
cd $R || exit 1
n=0
while :; do
  git fetch -q origin feat/fork feat/vfs-persistence feat/system-policy 2>/dev/null
  ok=1; for b in feat/fork feat/vfs-persistence feat/system-policy; do git merge-base --is-ancestor $MAIN origin/$b 2>/dev/null || ok=0; done
  [ $ok = 1 ] && break
  n=$((n+1)); [ $n -gt 30 ] && { echo "after 30 minutes not all three branches sit on $MAIN: $(for b in feat/fork feat/vfs-persistence feat/system-policy; do echo "$b $(git rev-parse --short origin/$b)"; done | tr '\n' ' ')"; exit 2; }
  sleep 60
done
echo "branches at $(date +%H:%M:%S): fork $(git rev-parse --short origin/feat/fork), vfs-persistence $(git rev-parse --short origin/feat/vfs-persistence), system-policy $(git rev-parse --short origin/feat/system-policy)"
add() { [ -d $W/$1 ] || git worktree add -q --detach $W/$1 $2; echo "$1 $(git -C $W/$1 rev-parse --short HEAD)"; }
add opt-n0 $MAIN; add opt-n1 origin/feat/fork; add opt-n2 origin/feat/vfs-persistence; add opt-n3 origin/feat/system-policy
for k in 0 1 2 3; do
  cd $W/opt-n$k || exit 1; mkdir -p build-log; export TMPDIR=$PWD/build-log
  gate; t=$(date +%s)
  nice -n 19 make B=build-n dist > build-log/make.txt 2>&1
  echo "opt-n$k $(git rev-parse --short HEAD): make exit $? in $(( $(date +%s) - t )) s, ended $(date +%H:%M:%S), warnings $(grep -ci warning build-log/make.txt), kernel $(wc -c < build-n/kernel.wasm 2>/dev/null) initrd $(wc -c < build-n/initrd.tar 2>/dev/null)"
  grep -i "error" build-log/make.txt | head -3 | cut -c1-200
done
for k in 0 1 2 3; do cd $W/opt-n$k; export TMPDIR=$PWD/build-log; gate
  echo "opt-n$k through init: $(nice -n 19 timeout 90 node tools/run.mjs --build=build-n --init=/bin/init '--args=/bin/sysbench --json --only getppid,spawn_sh' 2>&1 | grep -a '"name"\|init:\|rror' | cut -c1-70 | tr '\n' ' ')"
done
cd $W/opt-n3; echo "opt-n3 as root: $(nice -n 19 timeout 90 node tools/run.mjs --build=build-n --init=/bin/init '--args=--root /bin/sysbench --json --only getppid,spawn_sh' 2>&1 | grep -a '"name"\|init:\|rror' | cut -c1-70 | tr '\n' ' ')"
echo "build-n done $(date +%H:%M:%S)"
