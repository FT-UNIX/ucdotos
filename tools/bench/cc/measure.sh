#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Take the ccbench timings: N whole runs of the program in each mode, JSON kept per run.
# Run it through quiet.sh (load below 3, quiet lock held):
#   sh tools/bench/cc/quiet.sh "who" sh tools/bench/cc/measure.sh OUT-DIR N MODE...
# MODE is one or more of:
#   stub=PROGRAM      under Node with bin/cc/tests/run.mjs (no kernel: only the generated code and V8)
#   node=IMAGE-DIR    under Node inside UC.OS (tools/run.mjs, /bin/ccbench of that image)
#   chromium=IMAGE-DIR  in headless Chromium inside UC.OS (tools/browser.mjs)
# Each run stops with an error if the load is 3 or more when it starts.
# Then: node tools/bench/cc/report.mjs --base=cc OUT-DIR/stub-*.json
set -u
OUT=$1; N=$2; shift 2
cd "$(cd "$(dirname "$0")/../../.." && pwd)"
mkdir -p "$OUT"
RUNS=${RUNS:-9}
for m in "$@"; do
  kind=${m%%=*}; arg=${m#*=}
  i=1
  while [ $i -le $N ]; do
    l=$(cut -d' ' -f1 /proc/loadavg)
    if ! awk "BEGIN{exit !($l < 3)}"; then echo "measure: load $l, stopping before $kind run $i"; exit 3; fi
    f="$OUT/$kind-$i.json"
    case $kind in
    stub) timeout 60 node bin/cc/tests/run.mjs "$arg" --json --runs $RUNS > "$f" ;;
    node) timeout 60 node tools/run.mjs --build="$arg" --init=/bin/ccbench --args="--json --runs $RUNS" > "$f" ;;
    chromium) timeout 60 node tools/browser.mjs --build="$arg" --query="scale=1&cmdline=$(node -e 'process.stdout.write(encodeURIComponent(process.argv[1]))' "init=/bin/ccbench -- --json --runs $RUNS")" --script=tools/bench/page-log.mjs > "$f" ;;
    *) echo "measure: unknown mode $kind"; exit 2 ;;
    esac
    echo "measure: $kind run $i: exit $?, load at start $l, $(grep -c '"name"' "$f") rows -> $f"
    i=$((i+1))
  done
done
