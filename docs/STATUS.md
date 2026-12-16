# Status

Last updated: 2026-11-26, about 02:00 (Lisbon time). This file goes stale fastest:
update it whenever you finish, break or start something.

## 1. What works today

One image (`make B=... dist`, 50 programs, 7.8 MB of which 5.8 MB is fonts; 3.8 MB as the
`initrd.tar.gz` the page loads when it is there) boots
in Chromium to a tiling desktop.

| Area | State | Evidence |
|---|---|---|
| Kernel | processes, files, pipes, poll, ptys with line discipline and Ctrl-C, unix sockets, framebuffer, input, time slicing, CPU accounting; audited and fuzzed on 2026-11-26 (branch `fix/kernel-hardening`, not merged yet): inodes are freed, many crash, hang and leak bugs fixed | `ktest`: 109 of 109; `kfuzz` (system call fuzzer, `--init=/bin/kfuzz --args="SEED ITERATIONS"`, or `--args=regress` for the kept seeds): 82 campaign runs, 5.6 million calls; one trap inside the kernel seen once and not reproduced (see below) |
| Host and page | boots in Chromium 158 and under Node 26; real keyboard and mouse verified through the DevTools protocol | `tools/tests/browser-desktop.mjs` |
| C library | stdio, scanf, math, time, termios, getopt and the rest | `libctest`: 290 of 290 |
| Shell and 30 tools, `bc` | pipelines, redirections, control flow, functions, substitution, globbing; line editor, history, Tab completion, Ctrl-C (also stops shell loops) and Ctrl-D verified in the desktop | `sh-tests`: 238 of 238; `bin/sh/test/interactive.mjs`: 33 of 33 |
| Font rasterizer, drawing | bitmaps match FreeType's size and position; fuzzed | `tools/ttftest.c` |
| Window manager, bar, launcher | tiling, workspaces with a slide (`animation_ms`, 160 by default, 0 for none; up: picture moves left; down: right; drawn live each frame, so it uses no extra memory and windows keep updating; the bar stays fixed unless a fullscreen window hides it on one side, then it travels with the workspace that shows it; switching back mid-slide continues smoothly, any other switch mid-slide jumps), fullscreen, floating, themes, bad clients survive; zoom keys (Ctrl+= or Ctrl++, Ctrl+-, Ctrl+0) are taken by the manager and sent to the focused window as `UI_EV_ZOOM` | `bin/wm/tests/run.sh`: 8 of 8 scripts, 126 checks (90 older + 20 in `slide.mjs` + 16 in `zoom.mjs`). The tests close the welcome terminal at boot because they expect an empty desktop; `zoom.mjs` keeps it and needs `term` in the image |
| Terminal emulator | xterm-compatible; matches a reference emulator cell for cell on real program output. On `UI_EV_ZOOM` the font size moves 2 px per step (8 to 72 px), sharp, and the grid reflows | 315 + 68 checks; zoom in `bin/wm/tests/zoom.mjs`. `bin/term/tests/os/window.mjs` fails 1 of 4 ("second window is tiled narrower") without this change too: it predates the master/stack layout |
| vi, htop, fetch, sysbench | work in the desktop at one, two and three tiled windows, in both themes, and follow a theme switch live; sysbench and fetch adapt to coarse browser clocks | 360 native checks (those scripts are not in the repo); desktop scripts `bin/htop/shots.mjs`, `bin/vi/shots.mjs`, `bin/fetch/shots.mjs`, `bin/fetch/sysbench-shots.mjs` |
| Doom | runs full-screen and in a window, 35 fps, saves and loads | needs a WAD: none is in the image |
| C compiler and linker (`cc`, `ld`) | compile and link C inside UC.OS (`cc hello.c -o hello`); same object format and ABI as clang, so clang's `libc.a` links as is, and objects from the two compilers mix. Measured on `main` with the compiler (2026-11-26, Node): with ktest, libctest, sh, cat, echo, ls, wc, grep and sort built by cc and linked by our ld, ktest 109/109, libctest 290/290, sh-tests 238/238 (the other tools clang-built); inside the OS `cc h.c -o h && ./h` compiles and runs a program. Reported by the compiler's author on the tree before the kernel hardening merge, not repeated since: every program in `bin/` compiles and links with cc, Doom included; sh-tests 238/238 with all 30 tools built by cc; libctest 290/290 with the libc itself compiled by cc; the desktop script with wm, bar, launcher, term, vi, htop, fetch and tools built by cc; Doom's timedemo replays identically (5026 tics); inside UC.OS cc compiles itself and the second and third generations are byte-identical (178,869 bytes, 125 to 293 ms per build). Speed of the generated code: not measured yet. Not run in a real browser | `bin/cc/tests/run.sh`: 36 (18 programs against clang, 3 mixed, 15 diagnostics); random expressions against clang: 0 differences in 6,750 |
| Club content | the intro deck as files in `~/unix_club`, `man unix-club`, commented dotfiles | |
| Licence | GPL-2.0-or-later: `LICENSE`, `README.md`, SPDX tags | |
| Package manager (`dpkg`, `dpkg-deb`, `dpkg-query`, `apt`, `apt-get`, `apt-cache`) | `libpkg/` on the real `libarc`: .deb reading, the dpkg database and states, install, upgrade, remove and purge with shared directories, file conflicts, Replaces, conffiles, maintainer scripts and triggers; `apt update` from `file:` repositories (and `http:` through curl or wget, tested only with a fake downloader), SHA-256 checks from Release down, a CDCL dependency solver. Inside UC.OS, from a `file:` repository with `Packages.xz`, `apt update` then `apt install -y hello` installs four real Debian 13 packages (hello, libc6, libgcc-s1, gcc-14-base; 3.0 MB download, 14.1 MB installed) and `dpkg -l` lists them as installed (2026-11-26). Nothing installed can run yet (see section 2) | native: 272 of 272 (`libpkg/tests/run.sh`); in UC.OS: 37 of 37 (`libpkg/tests/os-test.sh`, compressed members and indexes); real repositories: 6 updates and 48 resolutions on Debian 13 and Ubuntu 26.04 for amd64, arm64 and riscv64, none failed (`real-repos.sh`, on the previous `main`); real packages inside UC.OS (`os-real.sh`): install, `dpkg -V`, remove, purge, autoremove and the Ubuntu `dpkg -i` path with the expected exit codes. 272 of 272, 37 of 37 and the real-package run repeated on the current `main` with the change, 2026-11-26 |
| Archives and compression (`libarc`) | Decompresses gzip, zlib, deflate, xz (LZMA2, delta) and zstd; compresses gzip; reads and writes tar and ar; MD5, SHA-256, SHA-512, CRC32, CRC64, XXH64. Tools: `gzip gunzip zcat`, `xz unxz xzcat` and `zstd unzstd zstdcat` (decompress only), `tar`, `ar`, `sha256sum sha512sum md5sum`. Natively it lists and extracts 8 real Debian and Ubuntu packages exactly as GNU tar and bsdtar do; inside UC.OS, 7 real packages (Debian hello, zlib1g, busybox-static, coreutils as xz; Ubuntu hello, busybox-static, coreutils as zstd) extract with `ar x` and `tar xf` to the same file contents as GNU tar on the host (2026-11-26, on `main` with the change) | `bash libarc/tests/run.sh`: 843 checks, 0 failed (899 with `ARC_DEBS` set to the 8 packages); `arc-tests.sh` in the OS: 52 of 52; `libarc/tests/os-debs.sh`: 7 of 7 packages identical; fuzzing (`libarc/tests/fuzz.c`) 4 runs of 55 s, about 1.15 million inputs, no errors. 2026-11-26: 843 and 52 of 52 on the current `main` with the change; the runs with real packages and the fuzzing on the previous `main` |

Committed: one commit on `main` (the first), pushed by an owner. Everything after it is uncommitted in the working tree: time slicing, `intr`, the process CPU clock, new `sysinfo` meaning, the browser test driver, the `crt0` argument fix, round 2 of the shell and the apps, and the context files.

## 2. Known problems

| Problem | Detail |
|---|---|
| Large directories are slow | A directory is a linked list. Creating a file in a directory of 40,000 entries takes about 1.6 ms (80 us at 2,500); listing it takes 0.76 s. 100,000 entries would take minutes to create. Options are in the kernel hardening report. |
| One call can grow kernel memory by up to 2 GiB | `ftruncate` or a write at a large offset makes a file that big for real (no sparse files), and wasm memory never shrinks. Whether to cap file size is an open question for the owners. |
| A trap inside the kernel looks like a program crash | The host reports it as the calling process dying with signal 11; the kernel's state after it is unknown. Nothing says so loudly. |
| One kernel trap from kfuzz is not understood | Seed 306 (4 workers, 20,000 calls) once trapped in `copy_from_user` with "function signature mismatch": the calling process's copy functions were not attached (a null table entry). Not reproduced in 3 reruns or 41 further runs with lifecycle checks on the host calls. |
| ktest's preemption check is sensitive to load | "a spinning process is preempted" failed after 5 fuzz runs out of about 120 (the parent slept 150 to 257 ms instead of about 40), always while several fuzz runs shared the machine; the same seeds passed when rerun. Cause not proven. |
| A pure CPU loop freezes the tab | Time slicing only works at system calls. Shell loops are covered (the shell calls `intr()` in every loop iteration, and Ctrl-C stops them). A C program that computes without calling the kernel still freezes everything. |
| Ctrl-C in a non-interactive script is untested | The code path exists (exit status 130); the test runners cannot send Ctrl-C to it. Also untested: Ctrl-C while the `read` builtin waits. |
| Speed figures in a browser are noisier and higher than under Node | Reading the clock costs about 120 ns in Chrome (330 ns before the performance pass) and it ticks every 0.1 ms. sysbench reports the resolution, shows `n/a` for the cold column there, and times rows on the process CPU clock. Run-to-run spread in Chromium is about 20%. See PERFORMANCE.md. |
| Doom has no game data in the image | The launcher entry starts it and it exits with "No IWAD file was found". Waits for an owner decision. |
| Doom has no sound | No audio device in the kernel. |
| Process start is slow | About 72 to 80 microseconds warm under Node (125 to 190 in Chromium), over 1 ms cold: every start instantiates a module and allocates its memory through the browser (PERFORMANCE.md section 4; the ideas tried there did not help in Chromium). |
| `clock_gettime` costs about 90 to 100 ns under Node and 190 to 220 ns in Chromium | The time comes from JavaScript (it was 100 to 160 and 350 to 450 ns before the performance pass). |
| `malloc`/`free` are slow under churn | About 55 times slower than glibc in `ubench` (first-fit list, every `free` walks it). See PERFORMANCE.md section 3. |
| The login message wraps in a 60-column terminal | `rootfs/etc/motd` lines are up to 68 columns. |
| Nothing persists | A reload starts from the image. |
| Times are UTC | No time zone data. |
| Window manager reaps children late | There is no child-exit notification; it reaps when it next wakes. |
| Terminal: no clipboard, italic drawn upright, mouse click reporting untested | |
| vi | every character is one column wide; with wrapped lines H, M, L and Ctrl-F/B count buffer lines, not screen rows |
| fetch measures `getppid` in 40 ms | too short for the engine to finish optimising, so it reads 15 to 40 ns where sysbench reports the warm figure |
| sysbench in a half-height window | its first lines scroll off; the table and footnote stay visible |
| Shell, without fork | `&` on a builtin runs in the foreground; a builtin at the end of a pipeline runs in the shell; functions defined inside `$(...)` stay defined |
| Safari is untested | JSPI support there rests on other projects' reports. |
| Firefox is untested | Only Chromium and Node were run. |
| Test scripts for vi, htop, fetch are not in the repo | They were written in a scratch directory. |
| tar cannot restore symbolic links, hard links, owners or special permission bits in the OS | The kernel answers `ENOSYS` for `symlink`, `link`, `chmod`, `chown`, `mknod`. tar warns once per kind and goes on (exit 0; `--strict` makes it 2); hard links become copies. |
| tar cannot restore file times in the OS | The kernel's `utimensat` ignores the times it is given and sets "now", and returns success, so tar cannot even tell. |
| Long names in packages | The kernel's file system takes path components of at most 63 bytes and paths of at most 255. tar reads longer names fine but creating such files fails with an error per file. In the 8 packages checked the longest component is 28 bytes and the longest path 68, so they fit; other packages may not. |
| Package manager: no signature checks | `apt update` checks SHA-256 sums from Release down but not the OpenPGP signature on `InRelease`. It warns on every update and no option silences it. |
| Package manager: nothing installed can run | Debian programs are Linux machine code; they wait for the binary engine. Maintainer scripts that need it are not run: installing `hello` skips libc6's preinst and postinst (with `--force-unrunnable-scripts`). Most scripts call Debian programs (`update-alternatives`, `dpkg-maintscript-helper`, debconf, `deb-systemd-helper`). |
| Package manager: what the kernel cannot do yet | No file modes, symbolic links, hard links or `fsync`: the tools warn once per kind and continue (symbolic links to files become copies; one link to a directory in libc6 is missing; hard links become copies). Installed files have mode 0600 and the install time as their time. Installing `hello` ends with "914 file operations were skipped". File names over 63 bytes fail with a message that gives the length and the limit, and the package is left not installed: `apt update` from Debian's updates and security suites and from any Ubuntu suite fails for that reason (apt's index file names are 67 to 85 bytes). |
| Stray build directories | `build-*` directories in the working tree are git-ignored and can be deleted by an owner. |

## 3. Not built

- The Worker half of the hybrid process model (real preemption, several cores). A design
  study with working prototypes (shared memory, messages, yield points, the whole OS in a
  Worker) and measurements is in `docs/WORKER-PROCESSES.md`; nothing is integrated, and the
  choice is waiting for the owners.
- `fork`, signals, threads, shared memory.
- Persistence, networking, sound.
- `/proc` contents, users and permissions, time zones, a clipboard.
- The minishell port (waiting for the repo from an owner).
- Running Linux programs: no libc port for recompiling them, no binary emulation.
- Unpacking the compressed image while it downloads (the page unpacks `initrd.tar.gz` after the download; whether to ship the `.gz` at all is open, see PERFORMANCE.md section 6).
- Package manager pieces: OpenPGP signature checks, `dpkg-deb --build`, apt pinning
  (`preferences`), dpkg's `updates/` journal, diversions and statoverrides, awaited
  triggers, debconf, an on-disk index cache.
- libarc: xz and zstd compression, bzip2, LZMA-alone (`.lzma`), xz BCJ filters, zstd
  dictionaries, sparse and multi-volume tar. Each is refused with a clear error.

## 4. Waiting for an owner

See DECISIONS.md section 3: Doom game data, Doom A/D keys, hosting, persistence,
networking, when to build the Worker path, sound, the minishell repo, a linking
exception for the libraries, the copyright holder line, the brand theme's placeholder
colours, clearing public use of the 42 glyphs, and the browser floor.

## 5. How this was built, in order

1. Research of every way to run an OS in a browser; the owners chose to build their own.
2. Kernel core, libc core, boot loader, Node test runner: first boot, self-test green.
3. Seven parallel subagents: font rasterizer and drawing; C library; shell and tools;
   editor, htop, fetch, speed demo; window manager, libui, bar, launcher; terminal
   emulator; Doom. Meanwhile the kernel gained ptys, sockets, framebuffer and input.
4. Two kernel bugs found by subagents and fixed: wrong process identity when two
   processes woke in the same instant (fixed with the per-process trampoline); a stale
   build caused by a temporary edit in the shared tree (process lesson, see
   DEVELOPMENT.md section 9).
5. Integration: one image, booted in Chromium. Licence applied. First commit.
6. Time slicing, Ctrl-C for the shell, real-browser test driver. Round 2 of fixes.
