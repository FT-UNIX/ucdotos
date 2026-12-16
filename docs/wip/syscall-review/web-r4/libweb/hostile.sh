#!/bin/bash
cd sysrev-work/web4-a
export ASAN_OPTIONS=detect_leaks=0
echo "##### reproducers"; ./runrepro.sh
echo "##### timing (O2)"
for f in pages/*.html; do echo "== $f"; /usr/bin/time -f "%e s %M KB" timeout 120 h/p $f 2>&1 | tr '\n' ' '; echo; done
echo "##### asan"
for f in pages/*.html; do r=$(timeout 300 h/pa $f 2>&1 | grep -E "ERROR|SUMMARY|runtime error" | head -2); [ -n "$r" ] && echo "== $f: $r"; done
echo "##### tree fuzz"
for s in 1 2 3 4 5 6 7 8; do python3 -I h/tfgen.py $s 3000 > fz$s.bin; timeout 600 h/tf fz$s.bin 2>&1 | grep -E "docs ok|ERROR|SUMMARY|#[0-5] |runtime error" | head -8; done
echo "##### webtest in OS"
timeout 900 node tools/run.mjs --build=build-g --init=/bin/webtest 2>&1 | grep -E "webtest:|FAIL" | head
