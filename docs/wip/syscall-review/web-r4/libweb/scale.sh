#!/bin/bash
cd sysrev-work/web4-a/pages
for f in ac10000 ac20000 ac40000 ac_noattr ac_end_i ac_once; do echo "== $f"; NOLAYOUT=1 timeout 300 ../h/p $f.html 2>&1 | head -1; done
cd ..
IN=$(cat <<'X'
awk 'BEGIN{printf "<b><span><div>"; for(i=0;i<20000;i++) printf "<i id=%d>", i; for(i=0;i<20000;i++) printf "</b>"}' > /tmp/ac.html
awk 'BEGIN{printf "<table>"; for(i=0;i<200000;i++) printf "<tr><td>x"; printf "</table>"}' > /tmp/tr.html
ls -l /tmp/ac.html /tmp/tr.html
time web --dump-dom /tmp/ac.html | wc -c
time web --dump-layout /tmp/ac.html | wc -c
time web --dump-layout /tmp/tr.html | tail -c 200
echo rc=$?
exit
X
)
timeout 900 node tools/run.mjs --build=build-g --init=/bin/init --args="/bin/sh" --input="$IN" 2>&1 | tail -30
