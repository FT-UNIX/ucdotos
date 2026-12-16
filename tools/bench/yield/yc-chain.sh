#!/bin/sh
# Yield choice for the development stream (owner said go, relayed 2026-12-04), recreated after the reboot. Heavy steps go through `job`.
# 1. make test on sy and h0. 2. Chromium rows of fix/ctl/y50/sy/g256/h0, 8 rounds. 3. stall on hostile 0,9,19,23,28,29, 2 rounds.
# 4. boot rows then terminal rows for fix/ctl/sy/h0, 16 rounds each. Timing steps take the bench lock below load 3.
W=${UC_ROOT:-$HOME/uc-os}/.worktrees; LOCK=${UC_ROOT:-$HOME/uc-os}/.track/bench.lock; O=opt-size/build-tmp/t2
take() { n=0; while [ "$(cut -d. -f1 /proc/loadavg)" -ge $1 ] || ! mkdir $LOCK 2>/dev/null; do n=$((n+1)); [ $n -gt 1440 ] && { echo "no quiet moment in 12 h"; exit 2; }; sleep 30; done; echo "the optimization stream $2 $(date +%H:%M:%S)" > $LOCK/owner; }
give() { rm -f $LOCK/owner; rmdir $LOCK; }
cd $W
for v in sy h0; do
  take 5 "test $v"
  (cd opt-fx$v && job -- nice -n 19 make B=build-o test > test-o.log 2>&1); echo "test $v exit $?"; grep -E '^\s+(ok|FAIL|fail)' opt-fx$v/test-o.log; tail -2 opt-fx$v/test-o.log
  give
done
abrun() { pl=$1; st=$2; want=$3; i=0
  while [ $i -lt 60 ]; do i=$((i+1))
    job -- sh opt-size/tools/bench/windows/watch-run3.sh 3 $pl opt-size/tools/bench/windows/plan-$pl.sh $O/$st.json 2>&1 | grep 'exit\|NOT RUN\|never' | cut -c1-120
    a=$(node -e "try{console.log(JSON.parse(require('fs').readFileSync('$O/$st.json')).rounds.length)}catch{console.log(0)}")
    echo "$pl rounds $a after window $i $(date +%H:%M)"; [ "$a" -ge $want ] && return 0; sleep 60
  done; }
abrun yc74 yc74 8
H=$W/$O/hc74; mkdir -p $H
for r in 1 2; do for v in 74 y50 sy g256 h0; do for part in a b; do
  [ $part = a ] && C=0,9,19 || C=23,28,29
  take 3 hc74
  (cd opt-fx$v && ONLY=$C timeout 590 job -- nice -n 19 node tools/shot.mjs --build=build-o --init=/bin/term --out=$H/shots --script=$W/opt-mem/tools/bench/mem/h74/hostile.mjs --quiet > $H/fx$v-$r$part.txt 2>&1); echo "fx$v $r$part exit $? $(grep -c 'longest host stall' $H/fx$v-$r$part.txt)"
  give; sleep 20
done; done; done
abrun ycb ycb74 16
abrun yct yct74 16
