#!/bin/bash
cd sysrev-work/web4-a
IN=$(cat <<'X'
echo '<p>hello' > /tmp/s.html
web --dump-dom /tmp/s.html; echo rc=$?
awk 'BEGIN{printf "<b><span><div>"; for(i=0;i<10000;i++) printf "<i id=%d>", i; for(i=0;i<10000;i++) printf "</b>"}' > /tmp/ac.html
ls -l /tmp/ac.html
date +%s; web --dump-dom /tmp/ac.html > /tmp/o.txt 2>&1; echo rc=$?; date +%s; wc -c /tmp/o.txt; tail -c 300 /tmp/o.txt
awk 'BEGIN{printf "<table>"; for(i=0;i<100000;i++) printf "<tr><td>x"; printf "</table>"}' > /tmp/tr.html
date +%s; web --dump-layout /tmp/tr.html > /tmp/o2.txt 2>&1; echo rc=$?; date +%s; wc -c /tmp/o2.txt; tail -c 300 /tmp/o2.txt
exit
X
)
timeout 1200 node tools/run.mjs --build=build-g --init=/bin/init --args="/bin/sh" --input="$IN" 2>&1 | tail -40
