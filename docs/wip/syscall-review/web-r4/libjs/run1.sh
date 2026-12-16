cd sysrev-work/web4-b
B=sysrev-work/web4-b-bin
export ASAN_OPTIONS=detect_leaks=1
echo "== asan"; $B/jstest --api rootfs/usr/share/tests/js 2>&1 | tail -5
echo "== gc16"; $B/jstest_gc16 rootfs/usr/share/tests/js 2>&1 | tail -5
cc -O2 -g -Ilibjs libjs/*.c $B/stall.c -lm -o $B/stall_o2
cc -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -DJS_MALLOC_DEBUG -Ilibjs libjs/*.c $B/stall.c -lm -o $B/stall_asan
echo "== gc0 per file"; for f in rootfs/usr/share/tests/js/*.js; do case $f in *19-gc*) continue;; esac; timeout 300 $B/jstest_gc0 $f 2>&1 | tail -1 | sed "s|^|$(basename $f): |"; done
