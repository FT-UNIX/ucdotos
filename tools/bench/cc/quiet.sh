#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Run one timing command under the machine rules (.track/MACHINE.md): only when the
# 1-minute load is below 3, holding the quiet lock, and release the lock afterwards.
# Does not wait: when the load is 3 or more, or the lock is taken, it says so and exits 3.
# The load before and after is printed next to the output.
# usage: sh tools/bench/cc/quiet.sh WHO COMMAND [ARGS...]
LOCK=${UC_ROOT:-$HOME/uc-os}/.track/bench.lock
WHO=$1; shift
l=$(cut -d' ' -f1 /proc/loadavg)
if ! awk "BEGIN{exit !($l < 3)}"; then echo "quiet: load $l is not below 3, not measuring"; exit 3; fi
if ! mkdir "$LOCK" 2>/dev/null; then
  if [ -n "$(find "$LOCK" -maxdepth 1 -name owner -mmin -10 2>/dev/null)" ]; then echo "quiet: lock held: $(cat "$LOCK/owner" 2>/dev/null)"; exit 3; fi
  echo "quiet: stale lock (owner file older than 10 minutes or missing), not touching it"; exit 3
fi
echo "$WHO, until $(date -d '+10 minutes' '+%H:%M')" > "$LOCK/owner"
echo "quiet: load before $(cut -d' ' -f1-3 /proc/loadavg) at $(date '+%Y-%m-%d %H:%M:%S')"
nice -n 19 "$@"
rc=$?
echo "quiet: load after $(cut -d' ' -f1-3 /proc/loadavg) at $(date '+%H:%M:%S')"
rm -f "$LOCK/owner"
rmdir "$LOCK"
exit $rc
