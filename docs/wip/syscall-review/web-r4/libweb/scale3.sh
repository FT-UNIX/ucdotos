#!/bin/bash
cd sysrev-work/web4-a
IN=$(cat <<'X'
awk 'BEGIN{for(i=0;i<3000;i++) printf "<div>"}' > /tmp/d3.html
web --dump-dom /tmp/d3.html | wc -c; echo rc=$?
awk 'BEGIN{for(i=0;i<20000;i++) printf "<div>"}' > /tmp/d20.html
web --dump-dom /tmp/d20.html | wc -c; echo rc=$?
awk 'BEGIN{printf "<p>"; for(i=0;i<3000;i++) printf "<b id=%d>x</p><p>", i}' > /tmp/rc.html
ls -l /tmp/rc.html
date +%s; web --dump-layout /tmp/rc.html | wc -c; echo rc=$?; date +%s
awk 'BEGIN{printf "<p>"; for(i=0;i<5000;i++) printf "<b id=%d>x</p><p>", i}' > /tmp/rc5.html
date +%s; web --dump-layout /tmp/rc5.html | wc -c; echo rc=$?; date +%s
exit
X
)
timeout 1500 node tools/run.mjs --build=build-g --init=/bin/init --args="/bin/sh" --input="$IN" 2>&1 | grep -v "^\[remote" | tail -30
