#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Runs A/B pairs (tools/size/abx.mjs) under the machine rules of .track/MACHINE.md.
# It takes the quiet lock when it is free, waits (holding it) up to 4 minutes for the load
# to fall below 3, runs the pairs it can within 8.5 minutes of taking the lock, releases the
# lock, and repeats until every pair is done or the time budget (seconds) is spent. A pair
# is only run when the load is below 3 at that moment (abx.mjs checks it again).
#   sh tools/size/quiet-ab.sh BUDGET_SECONDS OUT.jsonl PAIRS "A B WHAT MODE" ["A B WHAT MODE" ...]
# ABX_ARGS, when set, is passed to the program in place of --json.
LOCK=${UC_ROOT:-$HOME/uc-os}/.track/bench.lock
budget=$1; out=$2; pairs=$3; shift 3
start=$(date +%s)
export TMPDIR="$PWD/build-tmp"
load_below() { awk -v m="$1" '{exit !($1 < m)}' /proc/loadavg; }
have() { [ -f "$out" ] && grep -c "\"what\":\"$3\",\"mode\":\"$4\",\"side\":\"b\",\"build\":\"$2\",\"pair\":\"$1 against $2\"" "$out" || echo 0; }
mine() { [ -f "$LOCK/owner" ] && grep -q 'opt-size' "$LOCK/owner"; }
release() { mine && { unlink "$LOCK/owner"; rmdir "$LOCK"; }; }
split() { a=${1%% *}; r=${1#* }; b=${r%% *}; r=${r#* }; w=${r%% *}; m=${r#* }; }
trap 'release; exit 1' INT TERM HUP
left() {
  for spec in "$@"; do split "$spec"; [ "$(have $a $b $w $m)" -lt "$pairs" ] && return 0; done
  return 1
}
while left "$@"; do
  [ $(( $(date +%s) - start )) -gt "$budget" ] && { echo "budget spent"; break; }
  if [ -d "$LOCK" ] || ! load_below 5; then sleep 10; continue; fi
  mkdir "$LOCK" 2>/dev/null || { sleep 10; continue; }
  echo "opt-size (part C of the optimization stream), timing A/B, pid $$, until $(date -d '+9 minutes' '+%H:%M') at the latest" > "$LOCK/owner"
  held=$(date +%s)
  until load_below 3; do [ $(( $(date +%s) - held )) -gt 240 ] && break; sleep 5; done
  if load_below 3; then
    echo "lock taken $(date -d @$held '+%H:%M:%S'), quiet at $(date '+%H:%M:%S') (load $(cut -d' ' -f1 /proc/loadavg))"
    for spec in "$@"; do
      split "$spec"
      while :; do
        n=$(have $a $b $w $m)
        [ "$n" -ge "$pairs" ] && break
        [ $(( $(date +%s) - held )) -gt 500 ] && break 2
        nice -n 19 node tools/size/abx.mjs --a=$a --b=$b --what=$w --mode=$m --index=$n --out="$out" ${ABX_ARGS:+"--args=$ABX_ARGS"} >/dev/null 2>>"$out.err"
        rc=$?
        if [ $rc = 3 ]; then sleep 8; [ $(( $(date +%s) - held )) -gt 500 ] && break 2; continue; fi
        [ $rc != 0 ] && { echo "pair failed ($a $b $w $m), see $out.err"; break 2; }
      done
    done
  else
    echo "lock taken $(date -d @$held '+%H:%M:%S') but the load stayed at $(cut -d' ' -f1 /proc/loadavg): released"
  fi
  release
  sleep 45 # let others take the lock
done
release
echo "finished at $(date '+%Y-%m-%d %H:%M'), load $(cut -d' ' -f1 /proc/loadavg)"
