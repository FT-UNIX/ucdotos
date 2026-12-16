#!/bin/sh
# One timing window of this session. Usage: chunk3.sh LABEL PLANFILE (chunk2.sh plus run: any command)
# Never edit this file while a window is running: the shell reads it as it goes. Copy it to a new name.
# Takes the quiet lock first (never a lock that is not ours), waits under it for load below 3
# (at most 6 minutes), runs the plan (lines of: ab2 NAME A_TREE:BUILD B_TREE:BUILD TIMEOUT extra...),
# stops starting new passes 9 minutes after the first one started, releases the lock on every exit path.
W=${UC_ROOT:-$HOME/uc-os}/.worktrees; LOCK=${UC_ROOT:-$HOME/uc-os}/.track/bench.lock
OUT=$W/opt-size/build-tmp/t2; mkdir -p $OUT; export TMPDIR=$W/opt-size/build-tmp
label=$1; plan=$2
n=0
until mkdir $LOCK 2>/dev/null; do
  n=$((n+1)); [ $n -gt 120 ] && { echo "lock never free in 30 minutes: $(cat $LOCK/owner 2>/dev/null)"; exit 2; }; sleep 15
done
own() { echo "the optimization stream, $label; $1; taken $(date '+%H:%M'), at most 10 minutes of running" > $LOCK/owner; }
own "waiting for load below 3"
held=1 # release() acts once only: after it, a lock at that path is someone else's
release() { [ "$held" = 1 ] || return 0; held=0; rm -f $LOCK/owner; rmdir $LOCK 2>/dev/null; echo "lock released $(date '+%H:%M:%S') load $(cut -d' ' -f1-3 /proc/loadavg)"; }
trap 'release; exit 1' TERM INT HUP
trap release EXIT
echo "lock taken $(date '+%H:%M:%S') load $(cut -d' ' -f1-3 /proc/loadavg)"
n=0
until awk '{exit !($1<3)}' /proc/loadavg; do
  n=$((n+1)); [ $n -gt 36 ] && { echo "no quiet moment in 6 minutes under the lock (load $(cut -d' ' -f1-3 /proc/loadavg))"; release; exit 3; }
  sleep 10; touch $LOCK/owner
done
t0=$(date +%s)
ab2() { # NAME A_TREE:BUILD B_TREE:BUILD TIMEOUT EXTRA...
  name=$1; a=$2; b=$3; to=$4; shift 4
  [ $(( $(date +%s) - t0 + to )) -gt 600 ] && { echo "$name: NOT RUN, would pass 10 minutes"; return 1; }
  awk '{exit !($1<3.5)}' /proc/loadavg || { echo "$name: NOT RUN, load $(cut -d' ' -f1-3 /proc/loadavg)"; return 1; }
  own "running $name"
  echo "$name start $(date '+%H:%M:%S') load $(cut -d' ' -f1-3 /proc/loadavg)"
  nice -n 19 timeout $to node $W/opt-size/tools/bench/ab2.mjs --a=$W/$a --b=$W/$b "$@" > $OUT/$name.txt 2> $OUT/$name.err
  echo "$name exit $? $(date '+%H:%M:%S') load $(cut -d' ' -f1-3 /proc/loadavg)"
  grep -A40 "^mode" $OUT/$name.txt | grep -v '^{' | cut -c1-190
}
ab3() { # NAME SIDES BUDGET EXTRA...   (rounds accumulate in $OUT/NAME.json over several windows)
  name=$1; sd=$2; bud=$3; shift 3
  left=$(( 590 - ( $(date +%s) - t0 ) )); [ $bud -gt $left ] && bud=$left
  [ $bud -lt 60 ] && { echo "$name: NOT RUN, less than a minute left in the window"; return 1; }
  awk '{exit !($1<3.5)}' /proc/loadavg || { echo "$name: NOT RUN, load $(cut -d' ' -f1-3 /proc/loadavg)"; return 1; }
  own "running $name"
  echo "$name start $(date '+%H:%M:%S') load $(cut -d' ' -f1-3 /proc/loadavg) budget $bud s"
  ( cd $W && nice -n 19 timeout $((bud + 60)) node $W/opt-size/tools/bench/ab3.mjs --sides=$sd --state=$OUT/$name.json --budget=$bud "$@" > $OUT/$name.txt 2> $OUT/$name.err )
  echo "$name exit $? $(date '+%H:%M:%S') load $(cut -d' ' -f1-3 /proc/loadavg); $(head -1 $OUT/$name.txt | cut -c1-80)"
}
run() { # NAME DIR TIMEOUT CMD...   one command in DIR, output to $OUT/NAME.txt (a command that stops itself at the end of its own runs)
  name=$1; dir=$2; to=$3; shift 3
  left=$(( 590 - ( $(date +%s) - t0 ) )); [ $to -gt $left ] && to=$left
  [ $to -lt 60 ] && { echo "$name: NOT RUN, less than a minute left"; return 1; }
  awk '{exit !($1<3.5)}' /proc/loadavg || { echo "$name: NOT RUN, load $(cut -d' ' -f1-3 /proc/loadavg)"; return 1; }
  own "running $name"
  echo "$name start $(date '+%H:%M:%S') load $(cut -d' ' -f1-3 /proc/loadavg) timeout $to s"
  ( cd $dir && TMPDIR=$dir/build-tmp nice -n 19 timeout $to "$@" > $OUT/$name.txt 2> $OUT/$name.err )
  echo "$name exit $? $(date '+%H:%M:%S') load $(cut -d' ' -f1-3 /proc/loadavg)"
}
. $plan
release
exit 0
