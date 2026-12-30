#!/bin/sh
# Waits, without the lock, for the load to stay below 3 (two samples 15 s apart), then runs one
# timing window through chunk2.sh and prints the table. One window per call.
# Usage: watch-run.sh HOURS LABEL PLANFILE STATEFILE
D=${UC_ROOT:-$HOME/uc-os}/.worktrees/opt-size/tools/bench
hours=$1; label=$2; plan=$3; state=$4
max=$((hours*240)); n=0; q=0
while :; do
  if awk '{exit !($1<3)}' /proc/loadavg; then q=$((q+1)); else q=0; fi
  [ $q -ge 2 ] && break
  n=$((n+1))
  [ $n -gt $max ] && { echo "load never below 3 in $hours hours; now $(cut -d' ' -f1-3 /proc/loadavg) at $(date +%H:%M:%S)"; exit 4; }
  sleep 15
done
echo "quiet at $(date +%H:%M:%S): $(cut -d' ' -f1-3 /proc/loadavg)"
sh $D/windows/chunk3.sh "$label" "$plan"; rc=$?
echo "window ended with $rc at $(date +%H:%M:%S), load $(cut -d' ' -f1-3 /proc/loadavg)"
[ -f "$state" ] && node $D/ab3-table.mjs "$state"
exit $rc
