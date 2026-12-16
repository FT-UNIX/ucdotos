#!/bin/sh
# The engines agent's last repeats (its chain5.sh items c and d; a and b ran on 2026-11-26),
# one plan per quiet window through watch-run3.sh, 8 hours of watching each at most.
D=${UC_ROOT:-$HOME/uc-os}/.worktrees/opt-size/tools/bench/windows; O=${UC_ROOT:-$HOME/uc-os}/.worktrees/opt-size/build-tmp/t2
for p in c-fib c-sieve c-sort d; do
  echo "=== plan-e-$p $(date +%H:%M:%S)"
  sh $D/watch-run3.sh 8 "engines repeats: $p" $D/plan-e-$p.sh /nonexistent
  tail -4 $O/eng-$p.txt 2>/dev/null | cut -c1-200
  sleep 120
done
echo "chain-e done $(date +%H:%M:%S)"
