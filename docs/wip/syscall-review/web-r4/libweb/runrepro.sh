#!/bin/bash
cd sysrev-work/web4-a/repro
export ASAN_OPTIONS=detect_leaks=0
R=sysrev-work/web4-a/repro
for f in uaf-path keep ls dup append-uaf prepend-uaf rw-uaf p-innerhtml order marks viable pins pins2 outer-detach tbl rows attrs laughs; do
  echo "=== $f"; timeout 120 ../h/h $f.html "file://$R/$f.html" 2>&1 | grep -E "ERROR|SUMMARY|js\[|ms$|#[0-3] |runtime error" | head -14
done
for f in exfil origin fetchvar dl; do echo "=== $f (web origin)"; timeout 60 ../h/h $f.html "http://evil.example/p.html" 2>&1 | grep -E "ERROR|js\[" | head -30; echo "=== $f (local)"; timeout 60 ../h/h $f.html "file://$R/$f.html" 2>&1 | grep -E "ERROR|js\[" | head -30; done
for f in errhook errhook2 eh4 eh5 env-setter leak-error proxy; do echo "=== $f"; timeout 60 ../h/h $f.html "file://$R/$f.html" 2>&1 | grep -E "ERROR|js\[" | head -12; done
for f in selc-adopt selc-adopt2; do echo "=== $f"; DUMPDOM=1 timeout 60 ../h/pa $f.html 2>&1 | grep -E "ERROR|SUMMARY|#[0-4] |parse|^\|" | head -40; done
