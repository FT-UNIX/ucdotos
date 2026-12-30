#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Run every test suite in the repository against a build directory, one line per suite:
# ok, FAIL or SKIPPED (with the reason). Exits 1 if any suite failed.
#   sh tools/test-all.sh [build-dir]          (normally through: make B=build-NAME test-all)
# The build directory must hold a full build with dist (make B=build-NAME dist).
# Each suite's whole output goes to build-dir/test-logs/NAME.log; screenshots go to
# build-dir/shots/ and native scratch files to build-dir/native/.
# Optional parts and what they need:
#   vi, htop, fetch, sysbench, ttftest   python3 and cc (vi also compares with vim if installed)
#   term-native                          cc with AddressSanitizer; PIL and pyte are optional
#   doom-*                               a WAD in bin/doom/wads/ (game data is not in git)
#   browser                              Chromium: $CHROMIUM, or chromium, chromium-browser or
#                                        google-chrome on PATH
#   wm                                   off until pull request 2 lands, see below
# Environment: ONLY="name1 name2" runs only those suites; SUITE_TIMEOUT (seconds, default 900).

# Helpers run as their own process (sh tools/test-all.sh --helper NAME ...) so that timeout can
# stop them together with everything they started. The build directory comes in $TEST_B.
if [ "$1" = --helper ]; then
  cd "$(dirname "$0")/.." || exit 1
  B=$TEST_B
  # console PATTERN RUN.MJS-ARGS...: boot under tools/run.mjs; the last output line must match
  console() {
    pat=$1; shift
    out=$(node tools/run.mjs --build="$B" "$@" 2>&1)
    printf '%s\n' "$out"
    printf '%s\n' "$out" | tail -1 | grep -q -- "$pat"
  }
  # shot SHOT.MJS-ARGS...: a desktop script; it sets the exit status from its checks
  shot() { node tools/shot.mjs --build="$B" --quiet "$@"; }
  # native_cc NAME SOURCES...: build with the host cc into B/native/bin/NAME and run it
  native_cc() {
    command -v cc >/dev/null || { echo "$1: SKIPPED: no host C compiler (cc)"; return 77; }
    n=$1; shift
    mkdir -p "$B/native/bin"
    cc -Wall -o "$B/native/bin/$n" "$@" && "$B/native/bin/$n"
  }
  # py SCRIPT ARGS...: a native Python suite
  py() {
    command -v python3 >/dev/null || { echo "SKIPPED: python3 not found"; return 77; }
    python3 "$@" --build="$B"
  }
  # doom WAD SCRIPT DOOM-ARGS...: build a Doom image with that WAD and arguments, run a script
  doom() {
    wad=$1 script=$2; shift 2
    DOOM_BUILD="$B-doom" sh bin/doom/tests/mkimage.sh "$wad" "$@" &&
      node tools/shot.mjs --build="$B-doom" --init=/bin/doom --quiet --out="$B/shots/doom" --script="$script"
  }
  shift; "$@"; exit
fi

ME=$(cd "$(dirname "$0")" && pwd)/test-all.sh
cd "$(dirname "$0")/.." || exit 1
B=${1:-build}
export TEST_B="$B"
H="sh $ME --helper"
L=$B/test-logs
mkdir -p "$L"
TMO=${SUITE_TIMEOUT:-900}
nok=0 nfail=0 nskip=0
if [ ! -f "$B/kernel.wasm" ] || [ ! -f "$B/initrd.tar" ]; then
  echo "no $B/kernel.wasm or $B/initrd.tar: run make B=$B dist first"; exit 2
fi
command -v timeout >/dev/null || timeout() { shift; "$@"; } # no GNU timeout: run without a limit

wanted() { [ -z "$ONLY" ] || case " $ONLY " in *" $1 "*) return 0 ;; *) return 1 ;; esac; }
line() { printf '  %-8s %-15s %s\n' "$1" "$2" "$3"; }
skip() { wanted "$1" || return 0; nskip=$((nskip + 1)); line SKIPPED "$1" "$2"; }
# suite NAME COMMAND...: exit 0 is ok, 77 is SKIPPED (the reason is the last line that says
# SKIPPED), anything else is FAIL. The summary is the suite's last line that holds a count.
suite() {
  name=$1; shift
  wanted "$name" || return 0
  log=$L/$name.log
  t0=$(date +%s)
  timeout "$TMO" "$@" >"$log" 2>&1
  rc=$?
  secs=$(( $(date +%s) - t0 ))
  sum=$(grep -a -E '[0-9]+ (checks|passed|failed)|SKIPPED|no faults' "$log" | tail -1 | sed 's/^\[test\] //')
  case $rc in
    0) nok=$((nok + 1)); line ok "$name" "$sum (${secs}s)" ;;
    77) nskip=$((nskip + 1)); line SKIPPED "$name" "$(grep -a SKIPPED "$log" | tail -1 | sed 's/.*SKIPPED: *//')" ;;
    124) nfail=$((nfail + 1)); line FAIL "$name" "timed out after ${TMO}s; see $log" ;;
    *) nfail=$((nfail + 1)); line FAIL "$name" "${sum:-exit status $rc}; see $log" ;;
  esac
}

echo "test-all: $B (logs in $L)"
# --- the system suites (the same three as make test) ---
suite kernel      $H console ' 0 failed$' --init=/bin/ktest
suite libc        $H console ' 0 failed$' --init=/bin/libctest
suite shell       $H console ' 0 failed$' --init=/bin/sh --input='sh /usr/share/tests/sh-tests.sh\nexit\n'
# --- native: host cc, no OS ---
suite lineedit    $H native_cc le_test bin/sh/test/le_test.c bin/sh/lineedit.c
suite term-native env TERM_TEST_DIR="$B/term-native" sh bin/term/tests/run_tests.sh
suite ttftest     sh tools/ttftest.sh "$B"
suite vi          $H py bin/vi/tests/test_vi.py
suite htop        $H py bin/htop/tests/test_htop.py
suite fetch       $H py bin/fetch/tests/test_fetch.py
suite sysbench    $H py bin/fetch/tests/test_sysbench.py
# --- in the OS: headless under Node, with a screen ---
suite desktop     $H shot --script=tools/tests/desktop.mjs
suite sh-interactive $H shot --script=bin/sh/test/interactive.mjs
suite sh-welcome  $H shot --script=bin/sh/test/welcome.mjs
suite term-basic  $H shot --init=/bin/term --size=1280x720 --script=bin/term/tests/os/basic.mjs
suite term-apps   $H shot --init=/bin/term --size=1280x720 --script=bin/term/tests/os/apps.mjs
suite term-theme  $H shot --init=/bin/term --size=1280x720 --script=bin/term/tests/os/theme.mjs
suite term-window $H shot --init=/bin/wm --size=1280x720 --script=bin/term/tests/os/window.mjs
# The window manager suite fails on main: the default config now opens a welcome terminal at
# boot and bin/wm/tests/lib.mjs expects an empty desktop. Pull request 2 changes lib.mjs to
# close it. Once that is merged, replace the four lines below with:
#   suite wm sh bin/wm/tests/run.sh "$B"
# Until then UCOS_TEST_WM=1 runs it anyway (useful on a branch that has the fix).
if [ "$UCOS_TEST_WM" = 1 ]; then suite wm sh bin/wm/tests/run.sh "$B"
else skip wm "fails on main until pull request 2 lands (welcome terminal); UCOS_TEST_WM=1 runs it"; fi
# --- Doom: only with game data, which is not in git ---
wad=$(cd bin/doom/wads 2>/dev/null && ls doom1.wad freedoom1.wad 2>/dev/null | head -1)
if [ -n "$wad" ]; then
  suite doom-play     $H doom "$wad" bin/doom/tests/play.mjs -stats -selftest
  suite doom-timedemo $H doom "$wad" bin/doom/tests/timedemo.mjs -timedemo demo1 -stats
else
  skip doom "no WAD in bin/doom/wads/ (game data is not in git)"
fi
# --- a real browser ---
chromium=${CHROMIUM:-$(command -v chromium || command -v chromium-browser || command -v google-chrome || true)}
if [ -z "$chromium" ] || ! [ -x "$chromium" ]; then
  skip browser "no Chromium found (set CHROMIUM=/path/to/chromium)"
elif [ ! -f "$B/dist/kernel.wasm" ]; then
  skip browser "no $B/dist: run make B=$B dist"
else
  suite browser node tools/browser.mjs --build="$B" --chromium="$chromium" --script=tools/tests/browser-desktop.mjs
fi

echo "test-all: $nok ok, $nfail failed, $nskip skipped"
[ $nfail -eq 0 ]
