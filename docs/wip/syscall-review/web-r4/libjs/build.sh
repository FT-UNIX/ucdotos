set -x
cd sysrev-work/web4-b
O=sysrev-work/web4-b-bin
F="-g -O1 -fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=undefined -DJS_MALLOC_DEBUG -Ilibjs libjs/*.c bin/jstest/*.c -lm"
cc $F -o $O/jstest 2>&1 | grep -E "error|warning:" | head
cc $F -DJS_GC_STRESS -o $O/jstest_gc16 2>&1 | grep -E "error" | head
cc $F -DJS_GC_STRESS -DJS_GC_STRESS_BYTES=0 -o $O/jstest_gc0 2>&1 | grep -E "error" | head
cc -O2 -g -Ilibjs libjs/*.c bin/jstest/*.c -lm -o $O/jstest_o2 2>&1 | grep error | head
ls -la $O
