# arc: libarc and tools: ar, tar, gzip, xz, zstd, checksums

- **Branch / worktree:** `feat/archive-tools` in `.worktrees/arc`
- **Owner:** agent of the development stream
- **State:** ready for review (uncommitted in .worktrees/arc); throughput after tuning and in UC.OS PENDING (load stayed 5.6 to 6.3)
- **Updated:** 2026-11-26 08:10
- **Next step:** at load <= 3: native before/after/host + `sh libarc/tests/os-bench.sh build-arc FILES` (see Documentation notes)
- **Waiting on:** owner review; a quiet machine for the benchmark

## Done so far
- `libarc/arc.h` written first; the fixed block is exactly the brief's. Additions only below it.
- Decoders: gzip (multi-member), zlib, raw deflate, xz (LZMA2, delta; CRC32/CRC64/SHA-256; concatenated streams; index checked), zstd (skippable frames, XXH64). BCJ, zstd dictionaries, bzip2, sparse tar: refused with clear errors.
- Encoder: deflate (gzip/zlib/raw), levels 0-9, sizes within 0.1-2% of GNU gzip.
- ar read/write, tar read (ustar, GNU, pax) and write (GNU format).
- Tools: gzip (+ gunzip zcat xz unxz xzcat zstd unzstd zstdcat via ALIASES), tar, ar, sha256sum (+ sha512sum md5sum).
- Native: all listings of 8 real .debs (5 Debian xz, 3 Ubuntu zstd) match Python tarfile; extraction matches GNU tar and bsdtar.
- In UC.OS: `arc-tests.sh` 52/52. System suites still green (ktest 66, libctest 290, sh-tests 238).
- Fuzz (pre speed-edit code): 4 x 120 s, 2,026,310 inputs, no ASan/UBSan errors.

## Needs from others
- kernel: symlink/link/chmod/chown/mknod return ENOSYS; utimensat ignores the times and returns 0 (tar cannot tell). tar copes (warns once, copies hard links).

## Assumptions and questions for the owners
- memory cap 128 MiB for window/dictionary (real packages use 8 MiB).
- one gzip binary installed under 9 names by copying (Makefile ALIASES); same for sums.
- xz and zstd: decompress only. tar writes GNU format; ar writes names without slash (like dpkg-deb).
- tar replaces a hard link it cannot make by a copy.

## Log
### 2026-11-26 07:05
Tracking file created by the development stream. The agent keeps it from here on.

### 2026-11-26 07:02
State as above. For the coordinator: my `arc_md5` and `arc_sha512` layouts are byte-for-byte the ones the pkg worktree guessed:
`typedef struct { unsigned long long len; unsigned int h[4]; unsigned char buf[64]; unsigned n; } arc_md5;`
`typedef struct { unsigned long long len; unsigned long long h[8]; unsigned char buf[128]; unsigned n; } arc_sha512;`
abi/abi.h: I appended (under #ifndef guards) mknodat 33, symlinkat 36, linkat 37, fchmod 52, fchmodat 53, fchownat 54, fchown 55, readlinkat 78, AT_SYMLINK_NOFOLLOW, S_IFLNK, S_IFBLK, UTIME_NOW/OMIT, EXDEV, ELOOP, EOPNOTSUPP. Same names and numbers as pkg's; the two appended blocks will conflict textually on merge but not in meaning.
Baseline native throughput (llvm 124 MB tar): gzip 288 MB/s (host gzip 240), xz 60 (host 102), zstd 231 (host 486).

### 2026-11-26 07:08
ABI note for pkg: my `ar_member` has fields appended after `name[64]` and `size`: `unsigned long long size64; long long mtime; unsigned mode, uid, gid;`. Source written against the brief still compiles, but every object must be compiled with the same arc.h (mine): an `ar_member` allocated with the shorter struct from pkg's copy of arc.h and passed to my ar_next would be overrun. pkg's worktree should drop its own libarc/arc.h when the branches meet.

### 2026-11-26 07:14
Load notice received; stopped my running checks. Native suite (with 8 real .debs): 899 checks, 5 failed, all 4 inspected were test-script mistakes (fixed in the script, not re-run yet; 5th to be identified on the next run). Speed edits in progress (wild copies, locals in hot loops, 4-stream Huffman); they compile but are NOT re-tested yet. Throughput numbers: pending (load too high; one attempt at load 9 was noise and is discarded).

## Documentation notes
(For the documents stream. Already-made edits in my worktree to docs/STATUS.md, ARCHITECTURE.md, DEVELOPMENT.md, DECISIONS.md, PERFORMANCE.md and the man pages gzip.1, tar.1 are left as they are; everything they say is also here.)

- **New library `libarc/`** (`arc.h` interface, `arc_int.h` internals; `stream.c` input buffer, output window, format sniffing; `inflate.c` deflate/gzip/zlib decoder; `deflate.c` encoder + writer; `xz.c` xz/LZMA2/LZMA/delta; `zstd.c` Zstandard; `crc.c` CRC32 (slice-by-8), CRC64 (xz), Adler-32, XXH64; `hash.c` MD5, SHA-256, SHA-512; `ar.c`; `tar.c`). Built into `B/libarc.a`.
- **Build:** a program directory with an empty `USE_ARC` file links `libarc.a`; `-Ilibarc` is in UCFLAGS. A file `bin/NAME/ALIASES` (one name per line) makes the initrd rule copy `/bin/NAME` under each alias (no links in the file system). PROGS must name the real program (`gzip`), not an alias.
- **Programs:** `gzip` (aliases gunzip zcat xz unxz xzcat zstd unzstd zstdcat; behaviour from argv[0]); xz and zstd decompress/test/list only. `tar` (c t x f v z J --zstd -a -C -k -m -O -p --strip-components --owner --group --numeric-owner --strict; auto-detects compression on read; writes GNU format, gzip only). `ar` (t p x r q d; modifiers c v o D U s S). `sha256sum` (aliases sha512sum md5sum; -c, --tag, --quiet, --status, --strict, -w, --ignore-missing).
- **Formats read:** gzip (multi-member), zlib, raw deflate, xz (LZMA2, delta filter, CRC32/CRC64/SHA-256 checks, concatenated streams, padding, index verified against blocks), zstd (skippable frames, XXH64 checksum, frame size). tar: v7, ustar (prefix), GNU (L, K, base-256), pax (path, linkpath, size, uid, gid, uname, gname, mtime); 'g' headers skipped. ar: GNU and BSD long names.
- **Not supported (clear error):** bzip2, .lzma, xz BCJ filters, zstd external dictionaries, sparse tar, multi-volume tar; xz and zstd compression.
- **Limits:** window/dictionary cap 128 MiB by default (`ARC_MEMLIMIT_DEFAULT`, `arc_set_memlimit`, `-M` on xz/zstd); real packages use 8 MiB (5 Debian xz, 3 Ubuntu zstd checked 2026-11-26). pax/long-name record 1 MiB max, names up to 4095 bytes. Memory does not grow with data length (window grows only with output actually produced, up to dict + max(dict/4, 64 KiB) + unit).
- **libc additions:** `libc/src/arc_compat.c` (weak wrappers: symlink(at), link(at), readlink(at), chmod, fchmod, fchmodat, chown, lchown, fchown, fchownat, utimensat, futimens, mknod(at), mkfifo); prototypes appended to `unistd.h` and `sys/stat.h` (+ `dev_t`, `S_ISLNK`, `S_ISBLK`, `S_ISSOCK`). abi.h appended under #ifndef: SYS_mknodat 33, symlinkat 36, linkat 37, fchmod 52, fchmodat 53, fchownat 54, fchown 55, readlinkat 78, AT_SYMLINK_NOFOLLOW, S_IFLNK, S_IFBLK, UTIME_NOW/OMIT, EXDEV, ELOOP, EOPNOTSUPP.
- **Kernel gaps seen from tar (in the OS):** symlink/link/chmod/chown/mknod return ENOSYS: tar warns once per kind, continues, exit 0 (2 with --strict); hard links become copies. utimensat ignores the times and sets now, returning 0. File name components max 63 bytes, paths 255 (the 8 checked packages: longest component 28, longest path 68).
- **Tests:** native `bash libarc/tests/run.sh` (ARC_DEBS=dir for real .debs; work dir build-arctest/run.PID). In OS: `sh /usr/share/tests/arc-tests.sh` with fixtures in `rootfs/usr/share/tests/arc/` (8 files, about 9 KiB): 52/52 on 2026-11-26 (pre speed-edit build). Fuzzer `libarc/tests/fuzz.c` (`./fuzz SECONDS seeds...`). Benchmark `libarc/tests/arcbench.c`, in OS via `libarc/tests/os-bench.sh BUILD FILES`.
- **Verification so far:** native listings of 8 real packages identical to Python tarfile; extraction identical to GNU tar (content) and bsdtar (modes, types, link targets, mtimes; GNU tar differs only by its own artifact of leaving directory times at "now" when they hold symlinks). System suites unchanged: ktest 66/66, libctest 290/290, sh-tests 238/238 (2026-11-26 06:47, build without Doom).
- **Fuzzing 2026-11-26:** 4 x 120 s (before speed edits): gzip/zlib/deflate 370,951 inputs; xz 489,427; zstd 369,082; tar/ar containers 796,850; no ASan/UBSan errors.
- **Throughput baseline** (06:28, load 1.9, native, whole process, best of 3, libllvm19 data 124 MB): gzip 288 MB/s (host 240), xz 60.5 (host 101.5), zstd 231 (host 486). After tuning and in UC.OS: pending (load).
- **Assumptions (reversible):** see "Assumptions and questions" above, plus: tar restores owners only as uid 0 or with --same-owner; chmod only for setuid/setgid/sticky bits or -p.
- **Man pages written:** rootfs/usr/share/man/man1/gzip.1, tar.1 (new programs).

### 2026-11-26 07:26
Documentation notes section added. Message to the documents stream failed: session not reachable. The notes in this file are the record.

### 2026-11-26 07:32
After speed edits: gzip/xz/zstd decode checks (all host-produced variants, sanitizers) pass; fuzz 60 s on tuned decoders: 147,710 inputs, no memory errors. Rebuild of the UC.OS image queued until load <= 5.

### 2026-11-26 07:43
Milestone after speed edits: in-OS arc-tests 52/52 (build-arc rebuilt). Native suite with 8 real .debs: 899 checks, 1 failed: XXH64/MD5/SHA of empty input aborted under UBSan because update functions passed a NULL pointer with length 0 to memcpy. Fixed (early return on n == 0 in hash.c and crc.c); verified the 4 empty-input digests under UBSan. The other 4 failures of the earlier run were test-script mistakes, fixed, and pass now.
Doc note: native suite count is 899 checks (run.sh, ARC_DEBS set to 8 packages).

### 2026-11-26 07:56
In UC.OS under Node: 7 real packages (Debian hello, zlib1g, busybox-static, coreutils: xz; Ubuntu hello, busybox-static, coreutils: zstd) extracted with ar x + tar xf inside the OS; a hash of the contents of every regular file (archive order) is identical to the host's GNU tar extraction for all 7. Script: libarc/tests/os-debs.sh BUILD DEB...
Doc note: os-debs.sh is the in-OS real-package check; result above, 2026-11-26.

### 2026-11-26 08:06
Stopping. Benchmark queue stopped (never started: load never reached 3). To measure later: build-arc exists in .worktrees/arc; payload = Debian coreutils data.tar (20 MB) as .xz (from the package), .gz (gzip -6), .zst (zstd -19): `sh libarc/tests/os-bench.sh build-arc cu.tar.gz cu.tar.xz cu.tar.zst` for UC.OS, `cc -O2 libarc/tests/arcbench.c libarc/*.c` natively. Leftover git-ignored dirs in the worktree: build-arc, build-arc-full, build-arc-debs, build-arctest (owner may delete).
