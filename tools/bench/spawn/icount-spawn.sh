#!/bin/sh
# Instructions per process start on main 1a934da and the three kernel layers (opt-n0..3,
# build-n), counted with icount.py. No timing: it can run on a busy laptop, but each run
# still waits for load below 5 and for no quiet lock.
# Inside UC.OS, through init: an interactive sh runs ONE pipeline, "seq N | xargs -n 1 PROG",
# so xargs (the same source on all four trees) is the parent of N starts. Two values of N per
# program: the difference leaves the boot, the shell and the compile of the modules out.
#   icount-spawn.sh probe          one short run per side, output shown
#   icount-spawn.sh run REPS OUT   REPS passes over all sides, lines appended to OUT
#   icount-spawn.sh pipe REPS OUT  the same for a pipe workload: "yes | head -c N000000 | wc -c"
#                                  with N = 200 and 1000 megabytes (the table then reads per megabyte)
W=${UC_ROOT:-$HOME/uc-os}/.worktrees; D=$W/opt-size/tools/bench/spawn; LOCK=${UC_ROOT:-$HOME/uc-os}/.track/bench.lock
# LOW=3.5 in the environment: also wait while the load is below that (a quiet laptop belongs
# to the timed gate). SIDES="name:tree:flag ..." in the environment: other sides.
gate() { until awk -v lo=${LOW:-0} '{exit !($1<5 && $1>=lo)}' /proc/loadavg && [ ! -d $LOCK ]; do sleep 20; done; }
SIDES=${SIDES:-"main:opt-n0: ctl:opt-n0: k1:opt-n1: k2:opt-n2: k3r:opt-n3:--root k3u:opt-n3:"}
one() { # SIDE TREE ROOTFLAG N PROG... -> runs it; stdout of UC.OS on stdout
  side=$1; tree=$2; flag=$3; n=$4; shift 4
  gate
  nice -n 19 timeout 120 python3 -I $D/icount.py ${OUT:+--out=$OUT.tmp} -- node $W/$tree/tools/run.mjs --build=build-n --init=/bin/init "--args=${flag:+$flag }/bin/sh" "--input=seq $n | xargs -n 1 $*\nexit\n"
}
onep() { # SIDE TREE ROOTFLAG N -> N megabytes through two pipes
  side=$1; tree=$2; flag=$3; n=$4
  gate
  nice -n 19 timeout 300 python3 -I $D/icount.py ${OUT:+--out=$OUT.tmp} -- node $W/$tree/tools/run.mjs --build=build-n --init=/bin/init "--args=${flag:+$flag }/bin/sh" "--input=yes | head -c ${n}000000 | wc -c\nexit\n"
}
onef() { # SIDE TREE ROOTFLAG K WHAT -> K runs of "fsbench loop WHAT /tmp/sysbench.tmp" (2 million calls each)
  side=$1; tree=$2; flag=$3; k=$4; what=$5; cmds=; i=0
  while [ $i -lt $k ]; do cmds="${cmds}fsbench loop $what /tmp/sysbench.tmp\\n"; i=$((i+1)); done
  gate
  nice -n 19 timeout 300 python3 -I $D/icount.py ${OUT:+--out=$OUT.tmp} -- node $W/$tree/tools/run.mjs --build=build-n --init=/bin/init "--args=${flag:+$flag }/bin/sh" "--input=${cmds}exit\n"
}
onew() { # SIDE TREE ROOTFLAG N WHAT -> "wloop N" (N million writes of 64 bytes to /dev/null) or "wloop N getppid"
  side=$1; tree=$2; flag=$3; n=$4; what=$5; arg=; [ $what = write ] || arg=" $what"
  gate
  nice -n 19 timeout 300 python3 -I $D/icount.py ${OUT:+--out=$OUT.tmp} -- node $W/$tree/tools/run.mjs --build=build-n --init=/bin/init "--args=${flag:+$flag }/bin/sh" "--input=wloop $n$arg\nexit\n"
}
case $1 in
wloop) # icount-spawn.sh wloop REPS OUT: needs /bin/wloop in the image (tools/bench/spawn/wloop.c
       # copied to bin/); N in the lines is millions of calls (2 and 6)
  reps=$2; OUT=$3; : > $OUT.tmp
  r=0; while [ $r -lt $reps ]; do r=$((r+1))
    for s in $SIDES; do side=${s%%:*}; q=${s#*:}; tree=${q%%:*}; flag=${q#*:}
      for what in ${ROWS:-write getppid}; do for n in 2 6; do
        got=$(onew $side $tree "$flag" $n $what 2>&1 | grep -a -c "^wloop $what $n million: ")
        echo "$side $what $n $(tail -1 $OUT.tmp) load $(cut -d' ' -f1 /proc/loadavg) reported $got" >> $OUT
      done; done
    done
    echo "pass $r of $reps done $(date +%H:%M:%S), load $(cut -d' ' -f1 /proc/loadavg)"
  done ;;
fs)  # icount-spawn.sh fs REPS OUT: stat and open+close of /tmp/sysbench.tmp, the path sysbench
     # uses; N in the lines is millions of calls (2 and 6), so the table reads per million calls
  reps=$2; OUT=$3; : > $OUT.tmp
  r=0; while [ $r -lt $reps ]; do r=$((r+1))
    for s in $SIDES; do side=${s%%:*}; q=${s#*:}; tree=${q%%:*}; flag=${q#*:}
      for what in stat open; do for k in 1 3; do
        got=$(onef $side $tree "$flag" $k $what 2>&1 | grep -a -c "^fsbench loop $what /tmp/sysbench.tmp: ")
        echo "$side $what $((2*k)) $(tail -1 $OUT.tmp) load $(cut -d' ' -f1 /proc/loadavg) loops $got of $k" >> $OUT
      done; done
    done
    echo "pass $r of $reps done $(date +%H:%M:%S), load $(cut -d' ' -f1 /proc/loadavg)"
  done ;;
pipe)
  reps=$2; OUT=$3; : > $OUT.tmp
  r=0; while [ $r -lt $reps ]; do r=$((r+1))
    for s in $SIDES; do side=${s%%:*}; q=${s#*:}; tree=${q%%:*}; flag=${q#*:}
      for n in 200 1000; do
        got=$(onep $side $tree "$flag" $n 2>&1 | grep -a -c "^[[:space:]]*${n}000000[[:space:]]*$")
        echo "$side pipe $n $(tail -1 $OUT.tmp) load $(cut -d' ' -f1 /proc/loadavg) counted $got" >> $OUT
      done
    done
    echo "pass $r of $reps done $(date +%H:%M:%S), load $(cut -d' ' -f1 /proc/loadavg)"
  done ;;
probe)
  for s in $SIDES; do side=${s%%:*}; r=${s#*:}; tree=${r%%:*}; flag=${r#*:}
    echo "== $side"; OUT= one $side $tree "$flag" 3 /bin/echo started 2>&1 | grep -a -v '^\[' | tail -6 | cut -c1-120
    OUT= one $side $tree "$flag" 3 sh -c 'id -u' 2>&1 | grep -a -v '^\[' | tail -5 | cut -c1-120
  done ;;
run)
  reps=$2; OUT=$3; : > $OUT.tmp
  r=0; while [ $r -lt $reps ]; do r=$((r+1))
    for s in $SIDES; do side=${s%%:*}; q=${s#*:}; tree=${q%%:*}; flag=${q#*:}
      for n in 2000 10000; do
        one $side $tree "$flag" $n /bin/true > /dev/null 2>&1; echo "$side true $n $(tail -1 $OUT.tmp) load $(cut -d' ' -f1 /proc/loadavg)" >> $OUT
        one $side $tree "$flag" $n sh -c : > /dev/null 2>&1;   echo "$side sh $n $(tail -1 $OUT.tmp) load $(cut -d' ' -f1 /proc/loadavg)" >> $OUT
      done
    done
    echo "pass $r of $reps done $(date +%H:%M:%S), load $(cut -d' ' -f1 /proc/loadavg)"
  done ;;
esac
