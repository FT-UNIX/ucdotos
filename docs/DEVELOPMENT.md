# Developing UC.OS

How to build, run, test, extend and debug the system, and how to work in the tree when
several people or agents are in it at once.

## 1. Tools you need

| Tool | Used for | Version known to work |
|---|---|---|
| clang, wasm-ld, llvm-ar, llvm-objdump | everything | LLVM 23.1; 20 also builds. 18 and 19 do not: their default wasm32 CPU lacks bulk memory, so `lib/mem.s` does not assemble |
| make, tar | the build | GNU |
| Node.js | the test runners | 26 (needs JSPI: 24+; 22 has no `WebAssembly.Suspending`) |
| Chromium | `tools/browser.mjs` only | 158 |
| host `cc`, Python 3 | native test suites (`make test-all`) | GCC 16, Python 3.14 |
| optional: vim, FreeType headers, Python's PIL, pyte | parts of the native suites, see section 4 | Vim 9.2 |

No Emscripten, no wasi-sdk, no npm packages.

## 2. Building

```sh
make B=build-NAME                    # everything
make B=build-NAME PROGS="sh ls cat"  # put only these programs in the image
make B=build-NAME dist               # also assemble build-NAME/dist for a web server
```

- **Always pass your own `B=`.** The default is `build/`. Build directories are
  git-ignored. Each person and each agent uses a distinct one so that parallel builds
  cannot corrupt each other.
- `PROGS=` exists because every `bin/*.c` and `bin/*/` is a program, and someone else's
  half-written program would otherwise break your build.
- Outputs: `kernel.wasm`, `libc.a`, `libgfx.a`, `libui.a`, `bin/NAME` (wasm files with no
  extension), `root/` (the staged filesystem), `initrd.tar`, and with `dist`: `dist/`.
- There is no `clean` target on purpose. Use a new `B=` name. Do not `rm -rf`.
- The initrd is `rootfs/` plus the programs under `/bin`, as a plain ustar archive.
  The staging directory `root/` is only added to, never emptied: a file you removed from
  `rootfs/` stays in an old build directory's image. Another reason to use a fresh `B=`.

### What a program is

| Form | Rule |
|---|---|
| `bin/NAME.c` | one file, linked with `libc.a` |
| `bin/NAME/*.c` | every `.c` directly in the directory is compiled and linked. Subdirectories are not picked up (put tests there) |
| `bin/NAME/CFLAGS` | optional file: extra compiler and linker flags for that program |
| `bin/NAME/USE_GFX` | optional empty file: also link `libui.a` and `libgfx.a` |

`main` may be `main(void)`, `main(int, char **)` or `main(int, char **, char **)`.
The link tries `crt0_2.o` first and falls back to `crt0_3.o`.

To add a file to the image, put it under `rootfs/` at the path it should have.

## 3. Running

Three runners, all in `tools/`. All take `--build=build-NAME`.

**`run.mjs`: console only.** The program's stdin/stdout/stderr are `/dev/console`.

```sh
node tools/run.mjs --build=B --init=/bin/ktest
node tools/run.mjs --build=B --init=/bin/sh --input='echo hi | cat\nexit\n'
node tools/run.mjs --build=B --init=/bin/sysbench --args="--json"
```

`--input` types text and then sends end-of-file (the console buffer holds 1024 bytes, so
put long scripts in a file inside the image). `--args` are passed to the program.
`--debug` prints trap messages from the host. The console is not a terminal: terminal
ioctls return `ENOTTY` there. A program started as pid 1 has no environment.

**`shot.mjs`: headless with a screen.** Boots under Node with a framebuffer, drives the
input device with scripted events, writes PNG screenshots to `B/shots/`.

```sh
node tools/shot.mjs --build=B --script=tools/tests/desktop.mjs [--size=1280x720] [--init=/bin/wm] [--quiet]
```

A script's default export is `async (t) => {}` with `t.sleep t.shot t.key t.tap t.type
t.move t.click t.wheel t.resize t.pixel t.until t.log t.sys` (documented at the top of the
file). The runner exits with the status the script puts in `process.exitCode`.
`t.log` is everything printed to the console; the terminal's Ctrl+Alt+Shift+F12 hook
prints its visible text there, which is how scripts assert on what a terminal shows.

**`browser.mjs`: real Chromium.** Serves `B/dist` itself, launches headless Chromium and
drives it through the DevTools protocol with real key and mouse events. Same script API
plus `t.eval('js')`; `t.pixel` is async here (it takes a screenshot). The page keeps F12 for
the browser, so the terminal's text dump cannot be triggered from this runner. Run
`make B=... dist` first.

```sh
node tools/browser.mjs --build=B --script=tools/tests/browser-desktop.mjs
```

Do not set `TMPDIR` to a long path for it: Chromium refuses long socket paths.

**By hand:** `cd B/dist && python3 -m http.server 8000`, then open the page. URL
parameters: `?scale=1` (one framebuffer pixel per CSS pixel), `?cmdline=init=/bin/fbdemo`
(kernel command line), `?debug` (trap messages in the log), `?base=URL` (where to fetch
`kernel.wasm` and `initrd.tar`).

## 4. Tests

Two levels, both fail (non-zero exit) if any check fails:

```sh
make B=build-NAME test       # kernel, C library, shell and tools: seconds. Run it before you say something works.
make B=build-NAME test-all   # every suite in the repository: about 8 minutes. Run it before a pull request.
```

`test-all` (`tools/test-all.sh`) prints one line per suite: `ok` with its count, `FAIL` with
the log to read, or `SKIPPED` with the reason. Each suite's full output is in
`B/test-logs/NAME.log`, screenshots in `B/shots/`, native scratch files in `B/native/`.
`ONLY="vi htop" sh tools/test-all.sh B` runs some of them. Counts as of 2026-11-26:

| Suite (`test-all` name) | Run it alone (from the repository root) | Passes at |
|---|---|---|
| kernel (`kernel`) | `node tools/run.mjs --build=B --init=/bin/ktest` | `ktest: 66 checks, 0 failed` |
| C library (`libc`) | `node tools/run.mjs --build=B --init=/bin/libctest` | `libctest: 290 checks, 0 failed` (284 if `/bin/sh` is not in the image) |
| shell and tools (`shell`) | `node tools/run.mjs --build=B --init=/bin/sh --input='sh /usr/share/tests/sh-tests.sh\nexit\n'` | `sh-tests: 238 checks, 238 passed, 0 failed` |
| shell line editor (`lineedit`) | `cc -Wall -o /tmp/le_test bin/sh/test/le_test.c bin/sh/lineedit.c && /tmp/le_test` | `le_test: 42 checks, 0 failed` |
| terminal, native (`term-native`) | `sh bin/term/tests/run_tests.sh` | `test_vt: 315 checks, 0 failed`, 8 MB parser fuzz and renderer fuzz without faults |
| font rasterizer (`ttftest`) | `sh tools/ttftest.sh B` | `ttftest: 17 checks, 17 passed, 0 failed` (13 without FreeType) |
| vi (`vi`) | `python3 bin/vi/tests/test_vi.py --build=B` | `vi: 136 checks, 136 passed, 0 failed` |
| htop (`htop`) | `python3 bin/htop/tests/test_htop.py --build=B` | `htop: 101 checks, 101 passed, 0 failed` |
| fetch (`fetch`) | `python3 bin/fetch/tests/test_fetch.py --build=B` | `fetch: 111 checks, 111 passed, 0 failed` |
| sysbench (`sysbench`) | `python3 bin/fetch/tests/test_sysbench.py --build=B` | `sysbench: 16 checks, 16 passed, 0 failed` |
| desktop (`desktop`) | `node tools/shot.mjs --build=B --quiet --script=tools/tests/desktop.mjs` | `desktop: 16 checks, 16 passed, 0 failed`, six screenshots |
| interactive shell (`sh-interactive`) | `node tools/shot.mjs --build=B --quiet --script=bin/sh/test/interactive.mjs` | `interactive: 33 checks, 33 passed, 0 failed` |
| Ctrl-C in the first terminal (`sh-welcome`) | `node tools/shot.mjs --build=B --quiet --script=bin/sh/test/welcome.mjs` | `welcome: 2 checks, 2 passed, 0 failed` |
| terminal in the OS (`term-basic`, `term-apps`, `term-theme`) | `node tools/shot.mjs --build=B --init=/bin/term --size=1280x720 --script=bin/term/tests/os/NAME.mjs` | 23, 38 and 3 passed, 0 failed |
| terminal in a window (`term-window`) | `node tools/shot.mjs --build=B --init=/bin/wm --size=1280x720 --script=bin/term/tests/os/window.mjs` | `window: 4 passed, 0 failed` |
| real browser (`browser`) | `node tools/browser.mjs --build=B --script=tools/tests/browser-desktop.mjs` | `browser-desktop: 5 checks, 5 passed, 0 failed`, four screenshots |
| window manager (`wm`, skipped) | `sh bin/wm/tests/run.sh B` | 84 checks once pull request 2 lands; on main it fails because of the welcome terminal |
| Doom (`doom-play`, `doom-timedemo`) | `bin/doom/tests/mkimage.sh WAD ARGS`, then `shot.mjs` (see the script headers) | runs only if a WAD is in `bin/doom/wads/` (not in git) |

What the optional parts need, and what happens without them:

| Needs | For | Without it |
|---|---|---|
| host `cc` | every native suite | that suite is SKIPPED |
| Python 3 | vi, htop, fetch, sysbench, the FreeType comparison | SKIPPED |
| `vim` | the 92 vi scenarios whose expected result is what Vim saves | those scenarios are skipped, the suite says how many |
| FreeType headers (`pkg-config freetype2`) | 4 rasterizer checks against FreeType | skipped with a message |
| Python's PIL | PNG pictures (native suites, terminal scenes and render benchmark) | no pictures; checks unchanged |
| `pyte` (`pip install pyte`), plus `vim`, `top`, `man`, `less` | terminal conformance against a reference emulator (`bin/term/tests/conformance.py`) | skipped with a message |
| Chromium | `browser` | SKIPPED; set `CHROMIUM=/path` if it is not on PATH |
| a Doom WAD | `doom-*` | SKIPPED |

The native suites build the program with the host `cc` (everything OS-specific in vi, htop,
fetch and sysbench is behind `#ifdef __wasm__`), run it in a real pseudo-terminal with scripted
keys, and check the saved file and the screen through a small terminal interpreter
(`tools/vt.py`). They give the program a private `$HOME` under `B/native/`, so your own
`~/.config/ucos/theme` does not change the results. The native htop reads `/proc`, so it shows
the host's processes. The vi scenarios run the same keys in `vim -u NONE` and compare the bytes
each one saves.

Screenshot scripts with no checks, for a human to look at: `bin/vi/shots.mjs`,
`bin/htop/shots.mjs`, `bin/fetch/shots.mjs`, `bin/fetch/sysbench-shots.mjs`, `bin/term/tests/os/smoke.mjs`.

### Writing a test that does not depend on timing

The machine running the tests may be loaded (other builds, a CI runner). A fixed sleep followed
by one check passes on a quiet machine and fails on a busy one. Instead, poll for the state you
expect up to a generous deadline:

- in `shot.mjs` scripts: `await t.until(() => condition, ms)`, or `waitScreen(t, (s) => ...)`
  from `tools/tests/lib.mjs` to wait for text in the focused terminal;
- in the native Python suites: `p.until(lambda p: ..., timeout)`, `p.ready()` (the program has
  entered the alternate screen) and `p.settle()` (output has stopped) from `tools/vt.py`.

A script tells `shot.mjs` and `browser.mjs` that it failed by setting `process.exitCode = 1`
(`summary()` in `tools/tests/lib.mjs` does it).

Known timing limits (measured 2026-11-26):

- The kernel check "a spinning process is preempted (parent sleeps 40 ms, wakes on time)"
  allows at most 150 ms. On a loaded machine it measured 151 to 234 ms and failed (2 of 3 loaded
  runs here, 3 of 3 `test-all` runs in a 4-CPU Ubuntu container). Whether to loosen the bound is
  open; see the report that came with these suites.
- Under Node (`shot.mjs`), while a process in the OS spins without blocking, the runner's own
  timers are starved: one terminal text dump took about 16 s. Scripts therefore use fixed waits
  while a busy loop runs. In Chromium a window opened 166 ms after Alt+Enter in the same
  situation, so this is a limit of the Node runner, not something a user sees.

### Writing a kernel test

`bin/ktest.c` is one program that re-runs itself as helper children
(`ktest child-NAME`). Add a child mode at the top if you need a second process, add
`CHECK("what", condition)` lines, keep each check independent of timing where you can.
It must pass when started directly as pid 1.

## 5. Common tasks

**Add a program.** Create `bin/NAME.c`. Include the libc headers you need. It appears
as `/bin/NAME`. For a graphical program make `bin/NAME/` with a `USE_GFX` file and use
`libui/ui.h`; `bin/uidemo/` is the smallest example, `bin/fbdemo/` draws without a window
manager.

**Add a system call.** See ARCHITECTURE.md section 3.

**Add a device.** Give it an id in the `DEV_*` enum (`kernel/kernel.h`), create the node
with `vfs_mkdev()` in an init function called from `kmain`, return a `struct file` for it
from `dev_open()` in `kernel/main.c`, and implement `struct fops`.

**Add a launcher entry.** `rootfs/usr/share/applications/NAME.app` with `name=`, `exec=`,
`comment=`. Use `exec=term -e PROGRAM` for terminal programs.

**Add a theme.** `rootfs/usr/share/themes/NAME.theme` (format in `libui/theme.h`).
`Alt+t` cycles through the themes that exist.

**Change a default dotfile.** They are in `rootfs/etc/` and `rootfs/home/user/`. They are
written to teach: keep every line commented.

**Start a process from C.** `spawn(path, argv, envp, fdmap)` or `spawnp(file, argv,
fdmap)`. For a pipeline: create pipes with `pipe2(p, O_CLOEXEC)`, spawn each stage with
an `fdmap`, close your copies, `waitpid`. `bin/ktest.c` and `bin/sh/exec.c` show it.

## 6. Debugging

- `--debug` (runners) or `?debug` (page) prints why a process died: `memory access out
  of bounds`, `unreachable`, `indirect call signature mismatch`, `null function`.
- `kprintf()` in the kernel and `fprintf(stderr, ...)` in programs both reach the host
  console (the terminal emulator does not show the kernel console).
- A process "killed by signal 11" trapped. Signal 4 means its module failed to load.
- `llvm-objdump -d file` disassembles wasm objects and linked programs.
- A hang is usually a missed wake-up: something changed state without `wq_wake` on the
  queue a sleeper registered on. `ps` and `htop` show state `S` for sleeping.
- If results look impossible, suspect a stale `kernel.wasm` in your build directory and
  rebuild into a fresh `B=`.

## 7. Traps

1. **Exact signatures.** wasm type-checks calls. Old C that calls a function through
   the wrong prototype, or registers `int f(void)` as a `void (*)(void)`, links with a
   warning (fatal here) or traps at run time. Fix the declaration or add a wrapper.
2. **`main` is not special under `-ffreestanding`.** That is why two `crt0` objects exist.
3. **Weak definitions and archives.** If your object file defines a symbol weakly, the
   linker considers it resolved and never pulls the real definition out of `libc.a` or
   `libui.a`. For an optional dependency, declare the function weak, test its address at
   run time, and force the archive member with `-Wl,-u,symbol` in the program's `CFLAGS`
   (see `bin/doom/CFLAGS`).
4. **Restarted system calls.** See ARCHITECTURE.md section 4. In user code this shows
   up as short writes: use the libc's `write()`, which loops.
5. **One thread, cooperative.** Idle programs must block in `poll`, `read` or
   `nanosleep`. A loop that makes system calls is preempted every 8 ms; a loop that makes
   none freezes everything. In long pure computations, make a cheap call now and then.
6. **Benchmarks.** V8 has no on-stack replacement for wasm: a loop that is entered once
   stays in baseline code forever. Put the timed loop in a `noinline` function, call it
   many times, report the best batch and the first (cold) batch. Browser clocks tick
   every 0.1 ms (Chrome) or about 1 ms (Firefox): batches must be much longer than that.
7. **No `setjmp`.** Code that needs it has to be restructured.
8. **32-bit `long`.** `long` and pointers are 32 bits. File offsets are 32 bits.
9. **Text encoding.** The host decodes console output as UTF-8 in streaming mode.
   `printf("%-10s")` pads by bytes, not by characters.
10. **Wide tables in narrow terminals.** A tiled terminal can be 60 columns wide. Read
    the width with `TIOCGWINSZ` and adapt.
11. **Themes at run time.** Programs must not cache the theme from `$THEME`; the file
    `~/.config/ucos/theme` is the source of truth and can change while they run.
12. **The safety check on shell commands** (Claude Code specific): commands with complex
    here-documents, or `rm -rf` on a variable path, are blocked. Write files with the
    file tools and run plain commands.

## 8. Code conventions

Branch names, commit messages and pull requests: see `CONTRIBUTING.md`.


- C11, compact, readable; comments say why, not what. Two-space indent as in the tree.
- Every source file of ours starts with `// SPDX-License-Identifier: GPL-2.0-or-later`
  (`#` for make, shell, Python and assembly). Upstream Doom files keep their own headers.
- Kernel code takes user pointers as `u32` and never dereferences them.
- No em-dashes in comments, strings, dotfiles or docs.
- User-visible text follows BRAND.md: calm, plain, short.
- Programs must work both on a terminal and when their output is a pipe or the console.

## 9. Several people and agents in one tree

This project was built by one coordinating session plus parallel subagents. What made
that work, and what broke:

- **Strict file ownership.** Each agent owns named paths and edits nothing else. If it
  needs something outside them, it reports it instead of editing. Give every agent the
  list in its brief.
- **One build directory each** (`make B=build-NAME`).
- **Interfaces first.** The coordinator writes the shared headers (`abi/abi.h`,
  `libui/ui.h`, `libui/theme.h`) before agents start, so they can work against a contract
  while the implementation is still being written.
- **Each agent tests natively where it can** (the API is Linux-shaped, so terminal
  programs compile with the host `cc` behind a small `#ifdef __wasm__` layer) and in the
  OS with the runners.
- **Briefs state the hard facts**: no fork, no signals, single-threaded and cooperative,
  the console is not a terminal, exact signatures, no em-dashes, never delete directories,
  report only what you ran.
- **When the kernel or the host changes, tell every running agent to rebuild**, because
  `kernel.wasm` and `boot/host.mjs` must match.
- **Never put a deliberately broken line in the shared tree**, not even for ten seconds.
  It was done once to prove a regression test; another agent's build read the file in
  that window and then looked up to date. Copy the tree somewhere private instead.
- **Reports must be factual**: what was built, test counts, what was not tested, what
  was worked around. Verify the important claims yourself before repeating them.

When you (an agent) are started by a coordinator, your brief overrides nothing in
CLAUDE.md; if they conflict, stop and ask.
