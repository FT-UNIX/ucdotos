# make: our own make, compatible with GNU Make 4.4 makefiles

- **Branch / worktree:** `feat/make` in `.worktrees/make`
- **Owner:** agent of the development stream
- **State:** ready for review
- **Updated:** 2026-11-26 08:30
- **Next step:** review by the development stream; owner choices listed below
- **Waiting on:** nothing

## Done so far
- `bin/make/` (C, about 5,000 lines): parser, variables, all functions in the brief, pattern/static/double-colon/suffix rules, implicit search with chains and intermediates, vpath, second expansion, grouped targets, archives, -j N, recursive make, MAKEFLAGS. System layer `sys.c` has a POSIX and a UC.OS half.
- Differential suite `node bin/make/tests/run.mjs`: 367 cases in 13 files, all pass against host GNU Make 4.4.1 (native build with ASan/UBSan), run file by file under the load rules; stored expected outputs written to `bin/make/tests/expected/`.
- This repo's Makefile: `make -n` output identical to GNU Make under LC_ALL=C; native build `B=build-mk PROGS="true echo cat" -j2` works, libc.a and the three programs byte-identical to GNU Make's build (kernel.wasm differs between any two builds, also two GNU Make builds).
- In-OS suite `sh bin/make/tests/os/run.sh build-make`: 32 cases, 32 pass.
- Native perf (10,000 targets): parse 0.03 s (GNU 0.8 s), no-op 0.2 s (GNU 1.3 s).

## Needs from others
- kernel/vfs: file times have whole-second resolution; `struct stat` has no nanoseconds (make cannot tell two writes in the same second apart).
- kernel/vfs: opening an existing file with O_TRUNC and writing nothing (`: > f`) does not update its mtime.
- kernel/vfs: path lookup and file creation walk a linked list per directory: 10,000 files in one directory make a no-op build take 28 s, 95% in kernel `walk` and `vfs_create`.
- kernel: utimensat ignores the times argument (only "now").
- sh: no `set -e` / `sh -e` (used by `.POSIX` makefiles), no `trap`, no `command`; `tr` does not exist.

## Assumptions and questions for the owners
- Program name `make`; whether `gmake` should also exist. Not created.
- MAKE_VERSION reports 4.4.1 (for makefiles that test it). Reversible in main.c.
- CC defaults to `cc` (GNU's default). Built-in rules: the C/C++/asm/lex/yacc subset.
- No jobserver: a sub-make given -jN runs its own N jobs.
- Ctrl-C under UC.OS: the kernel kills make together with its recipe, so the half-made target is not deleted (native build does delete it, like GNU Make).

## Documentation notes
Already edited in the worktree before the docs rule (left as they are, for the documents stream to reconcile): docs/ARCHITECTURE.md (new "make" subsection at the end of section 13, one line in 12), docs/DEVELOPMENT.md (component suite rows + "Testing make"), docs/PERFORMANCE.md (new "make" table in section 3), docs/STATUS.md (one row in section 1 with placeholders MAKE_DIFF_COUNT and MAKE_OS_COUNT still to fill, six rows in section 2), docs/DECISIONS.md (four rows in section 2, three in section 3). The final counts are in the final report and below.

Facts the documentation should state:
- New program `/bin/make` in `bin/make/` (C): `make.h`, `util.c` (strings, hash tables, glob), `read.c` (parser), `var.c` (variables and expansion), `func.c` (functions, `$(shell)`), `rule.c` (file table, stat cache, vpath, pattern/suffix rules, implicit search), `run.c` (update walk, recipes, -j, child environment), `main.c` (options, MAKEFLAGS, remaking makefiles), `builtin.c` (built-in variables and C/C++/asm/lex/yacc suffix rules, `CC = cc`), `sys.c` (system layer: UC.OS `spawn` half and POSIX `fork/exec` half).
- Recipes: a line with no shell syntax is spawned directly (like GNU Make's execvp fast path), else `$(SHELL) $(.SHELLFLAGS) line` (default `/bin/sh -c`). `-C` is a chdir before reading. `$(shell)` reads a pipe2 pipe. `-j N` keeps N children and waits with wait4(-1); spawn failing with EAGAIN (process table full) waits for a child and retries. No jobserver. Remade makefiles: make spawns itself again and waits (no exec on UC.OS).
- Tests: `node bin/make/tests/run.mjs` (differential vs host GNU Make 4.x, stored outputs in `bin/make/tests/expected/` when GNU Make is absent, `--update` to refresh, defaults to one case at a time). In-OS: `sh bin/make/tests/os/run.sh build-NAME` (cases from `bin/make/tests/os/cases.mk`, generated into `rootfs/usr/share/tests/make/` by `node bin/make/tests/os/gen.mjs`). Shell survey: `rootfs/usr/share/tests/make/shell-survey.sh` (63 checks; 63 pass with host sh, 58 in UC.OS on 2026-11-26).
- Perf, 2026-11-26, load 7 to 11 (noisy): big.mk from `bin/make/tests/perf/gen.mk N=10000`: parse GNU 0.77-0.86 s / ours native 0.02-0.04 s / ours UC.OS 0.04 s; no-op with DEEP=1: GNU 1.31-1.38 s / ours 0.18-0.24 s / UC.OS 0.19-0.20 s; one flat directory in UC.OS: no-op 6.6 s, make -t 30.7 s, 95% in kernel walk/vfs_create (node --cpu-prof). Reproduce: instructions at top of gen.mk; UC.OS timing with `bin/make/tests/perf/stamp.mjs`.
- Real projects built natively with our make, byte-identical binaries to GNU Make's: this repo (`B=build-mk PROGS="true echo cat"`: libc.a and programs identical; `make -n` output identical under LC_ALL=C), kilo, lua 5.4.7, zlib 1.3.1 (make test passes), lz4 1.10.0.
- Known differences from GNU Make: -p output simpler, -d prints nothing extra, no jobserver, no load/guile, wildcard sorted by bytes not locale, MAKE_VERSION reports 4.4.1.
- UC.OS gaps (reproductions in final report): whole-second mtimes; O_TRUNC without write keeps mtime; utimensat ignores times; directory lookup linear; Ctrl-C kills make with its recipe so the target is not deleted; sh lacks set -e / sh -e, trap, command; no tr.

## Log
### 2026-11-26 08:30
Final: 367/367 differential cases (stored outputs written), 32/32 in UC.OS with the final binary, shell survey 58/63 in UC.OS. Added `rootfs/usr/share/man/man1/make.1`. Not run: kernel/libc/sh system suites (my change touches only bin/make and rootfs files), sqlite build (60 s rule), native flat-directory no-op re-measure after the += fix (load above 3). Build directories created in the worktree (git-ignored): build-make, build-mk, build-mk-gnu, build-mk-gnuc, build-mk-gnuc2.
### 2026-11-26 07:30
Real projects built natively with our make, compared with GNU Make 4.4.1: kilo, lua 5.4.7 (`make posix`), zlib 1.3.1 (configure, make, make test passes), lz4 1.10.0 (`make lib lz4`): all binaries byte-identical. UC.OS no-op build of 10,000 targets in small directories: 0.2 s; parse 0.04 s. Following the load notice: one job at a time, nice 19, runs under 60 s, waiting for load below 5 before each run. sqlite (autoconf) not tried: its compile would break the 60 s rule.
### 2026-11-26 07:05
Core make written and passing 298 differential cases natively, 32 inside UC.OS. Kernel and shell gaps listed above (reproductions in the final report). Fixed a quadratic += that made parsing a 12,000-line makefile take 2 s inside UC.OS (now 0.05 s).
