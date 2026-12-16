# arcpkg: libarc and the package manager joined, verified on current main, in two layers

- **Branch / worktree:** none (nothing committed). Layer 1: `.worktrees/arc-on-main` (detached at ddff3da; staged = the archive change, no further edits). Layer 2: `.worktrees/pkg-on-arc` (detached at ddff3da; staged = layer 1, unstaged and untracked = the package manager on the real libarc)
- **Owner:** integration agent of the development stream
- **State:** verified (both layers), waiting for review
- **Updated:** 2026-11-26 08:45
- **Next step:** the development stream reviews; the git stream commits layer 1, then layer 2 on top
- **Waiting on:** owner review; a quiet machine (load < 3) for timing measurements

## Done so far
- Layer 1 needs no change on current main. Native 899/0 failed (8 real .debs), in OS arc-tests 52/52, os-debs 7 real packages identical, system suites ktest 109, libctest 290, sh-tests 238, fuzz 4 x 55 s clean.
- Layer 2: stand-in and private arc.h gone; Makefile, abi.h, libc headers and pkg_compat.c reconciled; tests use the real library natively and in the OS. Native 272/272 (ASan+UBSan, twice), in OS 37/37 (now with xz/gzip/zstd members and a Packages.xz/.gz index), real-repos.sh 6 updates + 48 resolutions without failure, new os-real.sh installs real Debian packages inside UC.OS, system suites green, arc-tests 52/52 on the layer 2 image.
- Names over 63 bytes now give a clear message naming the length and the limit (apt update and dpkg unpack).

## Needs from others
- kernel/vfs: names up to 255 bytes (apt list names for Ubuntu and for Debian updates/security are 67 to 85 bytes; dpkg adds 9 bytes, ".dpkg-new", to every file name it unpacks). When the limit changes, update `PKG_NAME_LIMIT` in `libpkg/util.c` (63 under `__wasm__`).
- kernel/vfs: chmod (every installed file is 0600 today: `/usr/bin/hello` shows `-rw-------`), symlinks (libgcc-s1's `/usr/share/doc/libgcc-s1 -> gcc-14-base` is missing after install; libc6's `ld-linux-x86-64.so.2` link becomes a copy), hard links, chown, fsync, real utimensat (times are "now"; no warning, the kernel returns 0).

## Documentation notes
Facts for the documents stream, both layers, all run on 2026-11-26.

Layer 1 (archive library): everything in `.track/streams/arc.md` "Documentation notes" stands, with these updates:
- On current main (ddff3da), layer 1 applied unchanged. Native `ARC_DEBS=DIR bash libarc/tests/run.sh` with the 8 real packages: 899 checks, 0 failed. In UC.OS: `arc-tests: 52 checks, 52 passed`; `libarc/tests/os-debs.sh` with 7 real packages: identical to GNU tar. System suites with layer 1: ktest 109, libctest 290, sh-tests 238. Fuzz 2026-11-26 (4 runs of 55 s CPU, ASan+UBSan): gzip 103,032 inputs, xz 200,907, zstd 118,069, tar/ar/deb 729,037, no errors.
- arc.md quotes "ktest 66" for its own earlier run; on current main ktest is 109 (layer 1's docs edits do not state a ktest count).

Layer 2 (package manager), facts that replace what the package manager's own docs hunks say:
- `libarc/arc_standin.c` no longer exists. The package manager links the real libarc. Every sentence about the stand-in in the applied hunks of `docs/ARCHITECTURE.md` section 15 (the `libarc/arc_standin.c` line in the file table) and `docs/DEVELOPMENT.md` ("Work on the package manager": the stand-in sentences) is now false, and the STATUS.md row "Package manager: needs libarc" (in the rejected hunks below) must not be added.
- Build: `bin/NAME/USE_PKG` links `libpkg.a` and then `libarc.a` (Makefile `pkg_lib`; `arc_lib` now fires for `USE_ARC` or `USE_PKG`). There is one libarc rule (layer 1's). `libpkg.a` objects depend on `libpkg/pkg.h` and the libarc headers.
- `abi/abi.h`: one block from layer 1 (mknodat 33, symlinkat 36, linkat 37, fchmod 52, fchmodat 53, fchownat 54, fchown 55, readlinkat 78, AT_SYMLINK_NOFOLLOW, S_IFLNK, S_IFBLK, UTIME_NOW/OMIT, EXDEV, ELOOP, EOPNOTSUPP), then a short package manager block: SYS_fsync 82, SYS_fdatasync 83, SYS_umask 166, ENOTSUP (= EOPNOTSUPP). No number is defined twice.
- libc: `libc/src/arc_compat.c` (layer 1, weak) provides symlink(at), link(at), readlink(at), chmod, fchmod(at), chown, lchown, fchown(at), utimensat, futimens, mknod(at), mkfifo. `libc/src/pkg_compat.c` (layer 2) now has only fsync, fdatasync and umask (umask returns 022 when the kernel has no umask). Prototypes: fsync, fdatasync in `unistd.h`; umask in `sys/stat.h`. Each function is defined once in libc.a.
- Native tests: `sh libpkg/tests/build-native.sh OUTDIR` compiles `libpkg/*.c` and the real `libarc/*.c` (objects named `libpkg-X.o`, `libarc-X.o`). `sh libpkg/tests/run.sh /ABS/OUT`: 272 checks, 272 passed (ASan+UBSan, no sanitizer report in the log).
- In-OS test: `sh libpkg/tests/os-test.sh build-NAME`: 37 checks, 37 passed. The fixtures now have compressed members (control/data: xz/xz, gz/zst, zst/gz, xz/zst) and the repository offers only Packages.xz and Packages.gz, so apt decompresses inside UC.OS. `make -j2` removed from os-test.sh and os-bigindex.sh (the machine's load rule; plain `make`).
- `libpkg/tests/os-bigindex.sh PACKAGES_FILE [BUILD] [PKG...]` now also takes a Packages.xz: it builds a file: repository with a Release file in the image and runs `apt update` inside UC.OS, sampling apt with `ps` once a second, then the simulated installs. A plain Packages file still works as before.
- New `libpkg/tests/os-real.sh BUILD DEBIAN_DEB... -- UBUNTU_DEB...`: two file: repositories in a copy of the image (Debian: Packages.xz; Ubuntu: Packages.zst), then inside UC.OS apt update, apt install -y hello, dpkg -l, -L, -V (also after changing a file), apt remove, purge, autoremove; Ubuntu hello with dpkg -i --force-depends, -L, -V, -P; and the name-length limit (a repository at a long path, a package with a 60-byte file name). The .deb files are not in the repository. Run 2026-11-26 with Debian hello 2.10-5, libc6 2.41-12+deb13u5, libgcc-s1 14.2.0-19, gcc-14-base 14.2.0-19 (amd64, 3.0 MB) and Ubuntu hello 2.12.3-1 (zstd): everything as expected (see the log entry of 08:45).
- Real repositories (native, `real-repos.sh` on the 2026-11-26 mirror slice, real libarc decompressing every Packages.xz): Debian 13 and Ubuntu 26.04, amd64/arm64/riscv64: 6 updates, 6 base sets, 48 resolutions, none failed. `check-plan.py` was not re-run on these plans.
- Messages for names over the kernel's limit (`pkg_file_error` in `libpkg/util.c`, used by fetch.c, repo.c and dpkg.c): e.g. `apt: error: cannot copy .../Packages.zst to .../partial/..._Packages.zst.partial: file name too long: a name in this path is 85 bytes, and this system accepts at most 63 bytes per name` and `dpkg: error: cannot extract /usr/share/longname/nnnn...: file name too long: a name in this path is 69 bytes, and this system accepts at most 63 bytes per name` (the package is then left not installed, nothing half-done). apt update ends with exit 100. `decompress_to` in repo.c now reports a failure to create its output file (it was silent before).
- What a real install inside UC.OS looks like today (Debian hello + 3 dependencies): apt update, install, remove all exit 0; 4 packages "ii". Warnings during `apt install -y hello`: one line each for fsync, file modes, symbolic links (copying targets instead), libc6 preinst and libc6 postinst not run (with --force-unrunnable-scripts), then a summary: "914 file operations were skipped because the system does not support them: fsync files, set file modes, create symbolic links (copying targets instead)". The installed tree: all regular files present with correct contents (dpkg -V hello and dpkg -V libc6 print nothing; a changed file shows `??5??????`); every file mode 0600 and owner `user` (no chmod/chown); mtimes are the install time; libc6's one symlink became a copy of its target; libgcc-s1's directory symlink `/usr/share/doc/libgcc-s1 -> gcc-14-base` is missing (target is a directory in another package, so no copy). Nothing installed can run (Linux machine code).
- `apt autoremove` after `apt remove hello` keeps libc6, libgcc-s1 and gcc-14-base: libgcc-s1 has `Important: yes` (and `Protected: yes`), so it is in apt's root set and needs the other two. Same behaviour natively; it matches apt.
- `apt update` on a full Debian 13 main amd64 Packages.xz (9.7 MB; 68,829 stanzas) inside UC.OS under Node: works. Peak memory of the apt process: ps sampled 34,816 KiB before it exited; the same index loaded by the following apt-cache/apt-get runs reports "peak memory 35072 KiB" (28,156 KiB arena). TIME IS PENDING: the run took apt 2.5 s of process CPU time and about 8 s between two `date` stamps (1 s resolution, includes the 1 s ps sampling loop), but the load went from 2.98 to 4.39 during the run, so these are not valid measurements.

### Documentation notes: hunks not applied
The package manager's patch hunks for these files did not apply on top of layer 1. The tree keeps its current text. Note: the STATUS.md row "Package manager: needs libarc" is obsolete now (see above); the rest is the package manager engineer's text as written.

#### docs/DECISIONS.md (rejected hunks, verbatim from pkg.patch)

```diff
diff a/docs/DECISIONS.md b/docs/DECISIONS.md	(rejected hunks)
@@ -65,6 +65,13 @@ Notes that go with these:
 | Source files carry SPDX tags and **no copyright holder line**. | Whose name goes there is the owners' call. | Add a line to the headers and README. |
 | `.gitignore` excludes build output and `bin/doom/wads/`. | Game data licence is undecided. | Edit `.gitignore`. |
 | The club's source documents (guidelines, PDF, PowerPoint, `unix-club-logo/`) are **not in git**. | They contain phone numbers and e-mail addresses. | An owner can add redacted versions. |
+| Package tools are named **`dpkg`, `dpkg-deb`, `dpkg-query`, `apt`, `apt-get`, `apt-cache`**, with Debian's options and output. | Debian documentation and scripts then apply as written. | The six one-line mains in `bin/`. |
+| Debian files go under the placeholder root **`/debian`** (`root /debian` in `rootfs/etc/dpkg/dpkg.cfg`). | Option (a) of the open layout question, so tests have somewhere to go. | That one line; every path goes through the configured root. |
+| The native package architecture is **`amd64`** (`PKG_NATIVE_ARCH`). | A placeholder until the binary engine chooses. | `native-architecture` in dpkg.cfg, or `-DPKG_NATIVE_ARCH=`. |
+| No repository is enabled by default; `rootfs/debian/etc/apt/sources.list` has commented examples. | Default sources are an owner's choice, and there is no network yet. | Uncomment a line. |
+| A changed conffile with a new package version keeps the user's copy and saves the package's as `.dpkg-dist` (dpkg would ask). | There is no interactive prompt in a script-driven run. | `--force-confnew`. |
+| A maintainer script that cannot run makes the step fail (as dpkg does); `--force-unrunnable-scripts` turns that into "logged and treated as done". | Fails safe; the forced mode is explicit. | dpkg.cfg line `force-unrunnable-scripts`. |
+| `apt install` prompts unless `-y` or the change is exactly what was asked; Recommends are installed (`APT::Install-Recommends`). | apt's defaults. | apt.conf or `--no-install-recommends`. |
 | OS identity strings: `uname` reports `UC.OS`, release `0.1.0`, machine `wasm32`, host name `42lisboa`, user `user`. | Needed something. | `kernel/kernel.h`, `kernel/syscall.c`, `bin/init.c`. |
 
 ## 3. Open: an owner needs to choose
```

#### docs/DEVELOPMENT.md (rejected hunks, verbatim from pkg.patch)

```diff
diff a/docs/DEVELOPMENT.md b/docs/DEVELOPMENT.md	(rejected hunks)
@@ -28,7 +28,7 @@ make B=build-NAME dist               # also assemble build-NAME/dist for a web s
   cannot corrupt each other.
 - `PROGS=` exists because every `bin/*.c` and `bin/*/` is a program, and someone else's
   half-written program would otherwise break your build.
-- Outputs: `kernel.wasm`, `libc.a`, `libgfx.a`, `libui.a`, `bin/NAME` (wasm files with no
+- Outputs: `kernel.wasm`, `libc.a`, `libgfx.a`, `libui.a`, `libpkg.a`, `libarc.a`, `bin/NAME` (wasm files with no
   extension), `root/` (the staged filesystem), `initrd.tar`, and with `dist`: `dist/`.
 - There is no `clean` target on purpose. Use a new `B=` name. Do not `rm -rf`.
 - The initrd is `rootfs/` plus the programs under `/bin`, as a plain ustar archive.
@@ -43,6 +43,7 @@ make B=build-NAME dist               # also assemble build-NAME/dist for a web s
 | `bin/NAME/*.c` | every `.c` directly in the directory is compiled and linked. Subdirectories are not picked up (put tests there) |
 | `bin/NAME/CFLAGS` | optional file: extra compiler and linker flags for that program |
 | `bin/NAME/USE_GFX` | optional empty file: also link `libui.a` and `libgfx.a` |
+| `bin/NAME/USE_PKG` | optional empty file: also link `libpkg.a` and `libarc.a` (the package tools use it) |
 
 `main` may be `main(void)`, `main(int, char **)` or `main(int, char **, char **)`.
 The link tries `crt0_2.o` first and falls back to `crt0_3.o`.
```

#### docs/STATUS.md (rejected hunks, verbatim from pkg.patch)

```diff
diff a/docs/STATUS.md b/docs/STATUS.md	(rejected hunks)
@@ -21,6 +21,7 @@ in Chromium to a tiling desktop.
 | Doom | runs full-screen and in a window, 35 fps, saves and loads | needs a WAD: none is in the image |
 | Club content | the intro deck as files in `~/unix_club`, `man unix-club`, commented dotfiles | |
 | Licence | GPL-2.0-or-later: `LICENSE`, `README.md`, SPDX tags | |
+| Package manager (branch `feat/package-manager`, uncommitted) | `dpkg`, `dpkg-deb`, `dpkg-query`, `apt`, `apt-get`, `apt-cache` in `libpkg/`: .deb reading, the dpkg database and states, install/upgrade/remove/purge with shared directories, file conflicts, Replaces, conffiles, maintainer scripts and triggers; `apt update` from `file:` (and `http:` through curl or wget, tested only with a fake downloader), SHA-256 checks, a CDCL dependency solver | native: 272 of 272 (`libpkg/tests/run.sh`); in UC.OS: 37 of 37 (`libpkg/tests/os-test.sh`); 48 real resolutions on Debian 13 and Ubuntu 26.04, every plan checked by an independent checker |
 
 Committed: one commit on `main` (the first), pushed by an owner. Everything after it is uncommitted in the working tree: time slicing, `intr`, the process CPU clock, new `sysinfo` meaning, the browser test driver, the `crt0` argument fix, round 2 of the shell and the apps, and the context files.
 
@@ -47,6 +48,10 @@ Committed: one commit on `main` (the first), pushed by an owner. Everything afte
 | Safari is untested | JSPI support there rests on other projects' reports. |
 | Firefox is untested | Only Chromium and Node were run. |
 | Test scripts for vi, htop, fetch are not in the repo | They were written in a scratch directory. |
+| Package manager: no signature checks | `apt update` checks SHA-256 sums from Release down but not the OpenPGP signature on InRelease. It warns on every update. |
+| Package manager: needs libarc | `libarc/arc_standin.c` is temporary; inside UC.OS it cannot decompress, so only uncompressed .deb members and plain `Packages` files work there today. |
+| Package manager: nothing installed can run | Debian programs are Linux machine code; they wait for the binary engine. Most maintainer scripts call Debian programs too (`update-alternatives`, `dpkg-maintscript-helper`, debconf, `deb-systemd-helper`). |
+| Package manager: kernel limits | the kernel refuses file names over 63 bytes and paths over 255. apt's own names for index files pass that for Debian's main suite but not for trixie-updates, security or any Ubuntu suite (67 to 84 bytes), so `apt update` from those fails inside UC.OS. None of the 949 paths of the 18 real Debian packages tested natively was too long; the archive as a whole was not measured. No symlinks, hard links, modes, owners or fsync yet (the tools warn once and continue). `utimensat` ignores the times given and sets "now". |
 | Stray build directories | `build-*` directories in the working tree are git-ignored and can be deleted by an owner. |
 
 ## 3. Not built
@@ -60,6 +65,9 @@ Committed: one commit on `main` (the first), pushed by an owner. Everything afte
 - `/proc` contents, users and permissions, time zones, a clipboard.
 - The minishell port (waiting for the repo from an owner).
 - Running Linux programs: no libc port for recompiling them, no binary emulation.
+- Package manager pieces: OpenPGP signature checks, `dpkg-deb --build`, apt pinning
+  (`preferences`), dpkg's `updates/` journal, diversions and statoverrides, awaited
+  triggers, debconf, an on-disk index cache.
 - A compressed image for hosting (the 7.3 MB initrd gzips to roughly half; not wired in).
 
 ## 4. Waiting for an owner
```

## Assumptions and questions for the owners
Kept as the two engineers chose (owners to confirm); see also arc.md and pkg.md:
- Program names: dpkg, dpkg-deb, dpkg-query, apt, apt-get, apt-cache; gzip with aliases gunzip zcat xz unxz xzcat zstd unzstd zstdcat; sha256sum with sha512sum md5sum; tar; ar.
- Placeholder root `/debian`, architecture amd64, no default sources, unsigned repositories with a warning, failing scripts without `--force-unrunnable-scripts`.
- libarc memory cap 128 MiB; xz/zstd decompress only; tar writes GNU format; hard links become copies.
My own mechanical choices (reversible):
- `pkg_compat.c` keeps the package manager's strong (not weak) definitions of fsync, fdatasync, umask. fdatasync and umask are not called by libpkg today; kept because the engineer put them there. Reverse: delete them or mark them weak like arc_compat.c.
- `PKG_NAME_LIMIT` 63 (wasm) / 255 (host) is a constant in `libpkg/util.c`, used only in the error text. Reverse: drop the number from the message.
- New script `libpkg/tests/os-real.sh` (name chosen by me).
- `make -j2` removed from os-test.sh and os-bigindex.sh.
- Test fixtures in os-test.sh now use compressed members; the plain-archive path stays covered natively ("none none" combination in run.sh).

## Log
### 2026-11-26 08:10
Started. Read .track/README.md, arc.md, pkg.md, CLAUDE.md, CONTRIBUTING.md, docs/DEVELOPMENT.md. Real packages for the native suite: the author's 8 in the session scratchpad `debs/` (5 Debian, 3 Ubuntu). Load 5.0 at start.

### 2026-11-26 08:30
Layer 1 (arc-on-main, staged, no changes needed):
- native `ARC_DEBS=<8 real debs> bash libarc/tests/run.sh`: 899 checks, 0 failed (includes the author's NULL/0 memcpy fix, re-run in full).
- in UC.OS (build-arc, PROGS="sh echo cat cp ls mkdir rm head seq wc gzip tar ar sha256sum ktest libctest"): arc-tests 52 checks, 52 passed; os-debs.sh with 7 real packages (Debian hello, zlib1g, busybox-static, coreutils; Ubuntu hello, busybox-static, coreutils): "7 packages, all identical".
- `make B=build PROGS=<every program except doom> test`: ktest 109/0 failed, libctest 290/0, sh-tests 238/238.
- fuzz, one at a time, 55 s CPU each under `timeout 60`, ASan+UBSan: gzip seeds 103,032 inputs; xz 200,907; zstd 118,069; tar/ar/deb 729,037. No errors.
- The in-OS build of layer 1 was started once at load 5.59 (rule says wait above 5); all later runs wait for load <= 5.

### 2026-11-26 08:34
Layer 2 tree made: `git worktree add --detach .worktrees/pkg-on-arc ddff3da`; layer 1 patch (`git diff HEAD --binary` of arc-on-main, 47 files) applied with `git apply --index`. pkg.patch applied to the working tree with `--reject --exclude='libarc/*'` (no stand-in, no private arc.h). Rejects: Makefile (2), abi.h, unistd.h, sys/stat.h, DECISIONS.md (1), DEVELOPMENT.md (2), STATUS.md (3). Code rejects resolved by hand; docs rejects saved below, verbatim.
Native suite against the real libarc, ASan+UBSan: 272 checks, 272 passed; no sanitizer report anywhere in the log.

### 2026-11-26 08:45
Layer 2 reconciled and verified (`.worktrees/pkg-on-arc`):
- Code: Makefile (pkg_lib, arc_lib for USE_ARC or USE_PKG, libpkg.a rule), abi.h (4 names after layer 1's block), unistd.h (fsync, fdatasync), sys/stat.h (umask), pkg_compat.c (only fsync, fdatasync, umask), build-native.sh (real libarc), os-test.sh (compressed members and index, no -j2), os-bigindex.sh (Packages.xz + real apt update, no -j2), new os-real.sh, util.c/pkg.h (`pkg_file_error`), fetch.c, repo.c (decompress_to checks its output file; store errors), dpkg.c (extract error).
- Native 272/272 twice (before and after pkg_file_error), no sanitizer output. real-repos.sh: 54 result rows, no failure.
- In OS: os-test 37/37; os-real as described in Documentation notes; os-bigindex with Debian main Packages.xz works, memory about 35 MB, time pending (load 3 to 4.4).
- `make B=build PROGS=<all except doom> test` on the layer 2 tree: ktest 109, libctest 290, sh-tests 238. arc-tests 52/52 on that image.
- Not run: browser/desktop suites, kfuzz, check-plan.py on the new plans, survey-scripts.py, the libarc fuzzer on layer 2 (libarc unchanged there), any throughput benchmark (load never below 3 for a whole run).
