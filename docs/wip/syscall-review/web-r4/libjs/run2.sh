B=sysrev-work/web4-b-bin
R=~/uc-os-review-repro
export ASAN_OPTIONS=detect_leaks=1
cd $B
run() { # bin file
  echo "=== $(basename $1) $2"; timeout ${T:-120} $1 $2 2>&1 | grep -v '^[0-9]* passed' | head -${H:-40}; echo "[rc=${PIPESTATUS[0]}]"
}
for f in $R/aaad0a7f70d971f66/files/*.js; do run $B/jstest $f; done
for f in $R/a01bc55c41a66aa1f/files/rev-js2/t/*.js; do case $f in *limits.js) T=600 run $B/jstest_o2 $f;; *) run $B/jstest $f;; esac; done
for f in $R/a174a56b98c4359e7/files/*.js $R/a174a56b98c4359e7/files/rev3/js/t/*.js; do run $B/jstest $f; done
echo "##### gc16 on GC-sensitive reproducers"
for f in $R/aaad0a7f70d971f66/files/t_apply.js $R/aaad0a7f70d971f66/files/t_desc.js $R/aaad0a7f70d971f66/files/t_join.js $R/aaad0a7f70d971f66/files/t_raw.js $R/a01bc55c41a66aa1f/files/rev-js2/t/ctor.js $R/a01bc55c41a66aa1f/files/rev-js2/t/matchall.js $R/a01bc55c41a66aa1f/files/rev-js2/t/presolve*.js $R/a01bc55c41a66aa1f/files/rev-js2/t/reduce*.js $R/a01bc55c41a66aa1f/files/rev-js2/t/strctor.js $R/a174a56b98c4359e7/files/primthis*.js; do run $B/jstest_gc16 $f; done
echo "##### fuzz_p under gc16 (and THROWN variant)"
T=900 run $B/jstest_gc16 $R/a174a56b98c4359e7/files/fuzz_p.js
(echo 'var THROWN = 1;'; cat $R/a174a56b98c4359e7/files/fuzz_p.js) > $B/t/fuzz_p_thrown.js
T=900 run $B/jstest_gc16 $B/t/fuzz_p_thrown.js
T=900 run $B/jstest_gc16 $R/a01bc55c41a66aa1f/files/rev-js2/t/fuzz.js
echo "##### new probes (asan, then gc16)"
for f in $B/t/n_*.js; do H=80 run $B/jstest $f; done
for f in $B/t/n_*.js; do H=80 run $B/jstest_gc16 $f; done
echo "##### stall (O2, stop requested at 200 ms)"
for f in $B/t/s_*.js; do S0=$(date +%s%N); timeout 30 $B/stall_o2 $f 200 > $B/t/out.txt 2>&1; rc=$?; S1=$(date +%s%N); echo "$(basename $f) rc=$rc wall=$(( (S1-S0)/1000000 ))ms :: $(tail -1 $B/t/out.txt | cut -c1-220)"; done
echo "##### sparse fuzz (asan then gc16)"
for f in $B/t/f_sparse_*.js; do T=600 H=20 run $B/jstest $f; done
for f in $B/t/f_sparse_1.js $B/t/f_sparse_2.js; do T=900 H=20 run $B/jstest_gc16 $f; done
