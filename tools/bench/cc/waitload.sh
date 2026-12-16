#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Wait until the 1-minute load average is below MAX, for at most SECONDS, and until
# nobody holds the quiet lock. Exit 0 when it is; exit 1 when the time is up.
# usage: sh tools/bench/cc/waitload.sh [MAX=5] [SECONDS=45]
MAX=${1:-5}; LIMIT=${2:-45}; t=0
LOCK=${UC_ROOT:-$HOME/uc-os}/.track/bench.lock
while :; do
  l=$(cut -d' ' -f1 /proc/loadavg)
  busy=0
  if [ -d "$LOCK" ] && [ "${MYLOCK:-0}" != 1 ]; then
    # a lock whose owner file is older than 10 minutes is stale
    if [ -n "$(find "$LOCK" -maxdepth 1 -name owner -mmin -10 2>/dev/null)" ]; then busy=1; fi
  fi
  if [ $busy = 0 ] && awk "BEGIN{exit !($l < $MAX)}"; then echo "load $l"; exit 0; fi
  [ $t -ge $LIMIT ] && { echo "load $l still not below $MAX after ${LIMIT}s (lock busy: $busy)"; exit 1; }
  sleep 3; t=$((t+3))
done
