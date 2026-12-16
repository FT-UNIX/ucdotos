B=sysrev-work/web4-b-bin
cd $B
for f in t/s_eval_direct.js t/s_eval_indirect.js t/s_function_ctor.js t/s_bound_call20k.js; do S0=$(date +%s%N); timeout 60 ./stall_o2 $f 200 > t/out.txt 2>&1; rc=$?; S1=$(date +%s%N); echo "$(basename $f) rc=$rc wall=$(( (S1-S0)/1000000 ))ms :: $(tail -1 t/out.txt | cut -c1-200)"; done
export ASAN_OPTIONS=detect_leaks=1
for f in t/f_sparse_*.js; do echo "== $f"; timeout 900 ./jstest $f 2>&1 | tail -15; done
for f in t/f_sparse_1.js t/f_sparse_3.js; do echo "== gc16 $f"; timeout 1200 ./jstest_gc16 $f 2>&1 | tail -15; done
