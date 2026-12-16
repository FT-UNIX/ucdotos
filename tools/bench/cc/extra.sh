#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# The measurements that go with the main tables. Run through quiet.sh:
#   sh tools/bench/cc/quiet.sh WHO sh tools/bench/cc/extra.sh OUT-DIR
# 1. cc compiling its own parse.c, gen.c and pp.c inside UC.OS, three times each, by phase
#    (needs: sh tools/bench/cc/ccspeed.sh build-ccos build-cand/phases/bin/cc, once).
# 2. Kernels calls and token with V8's wasm inlining on and off (round 3 program).
# 3. Chromium: round 3 twice, rounds 2 and 1 once (needs the build-bench* images).
# Every step is skipped when the load is 3 or more at its start.
OUT=$1
cd "$(cd "$(dirname "$0")/../../.." && pwd)"
mkdir -p "$OUT"
quiet() { l=$(cut -d' ' -f1 /proc/loadavg); awk "BEGIN{exit !($l < 3)}" || { echo "extra: load $l, skipping $1"; return 1; }; echo "extra: $1, load $l"; }
quiet "cc phases" && sh tools/bench/cc/ccspeed.sh build-ccos run | tee "$OUT/phases.txt"
quiet "inlining on" && timeout 60 node bin/cc/tests/run.mjs build-cc/ccbench3/ccbench --json --only calls,token > "$OUT/inl-on.json"
quiet "inlining off" && timeout 60 node --no-wasm-inlining bin/cc/tests/run.mjs build-cc/ccbench3/ccbench --json --only calls,token > "$OUT/inl-off.json"
quiet "chromium" && sh tools/bench/cc/measure.sh "$OUT/c3" 2 chromium=build-bench3
quiet "chromium" && sh tools/bench/cc/measure.sh "$OUT/c2" 1 chromium=build-bench2
quiet "chromium" && sh tools/bench/cc/measure.sh "$OUT/c1" 1 chromium=build-bench
