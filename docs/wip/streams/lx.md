# lx: Linux binary engine: guest architecture study, interpreter, ELF loader, Linux system call layer

- **Branch / worktree:** `feat/linux-binaries` in `.worktrees/lx`
- **Owner:** agent of the development stream
- **State:** ready for review (uncommitted in the worktree)
- **Updated:** 2026-11-26 09:05
- **Next step:** owner review; after the fork tree merges: build with -DLX_HAVE_PCLONE and test real fork; kernel signals into lx_sig_pending; speed on a quiet machine (Node and Chromium)
- **Waiting on:** nothing

## Done so far
- riscv64 (RV64GC) engine in `bin/lx/` (placeholder name `lx`): decoder, interpreter, soft-float, ELF loader, guest address space, path translation, Linux system call layer, signals, fork emulation. Builds natively and for UC.OS (114 KB wasm).
- Tests (native, `sh bin/lx/tests/run.sh`, with `LX_SCRATCH=` for Debian binaries): soft-float vs the x86 FPU 10 to 35 million checks 0 failed; decoder vs LLVM disassembler/assembler 59,560 encodings 0 mismatches; path module 29/29; ops.c differential (native vs riscv64 at 5 flag sets) all equal.
- Natively (host Linux): M1 own hello; M2 busybox-static script 37/37 (real fork and emulated fork); dash, bash, coreutils ls, dpkg --version, apt-get --version, perl -e, python3.13 -c 'print(1)' all run with Debian's real glibc and ld.so.
- In UC.OS under Node: M1; M2 busybox script 37/37 (emulated fork); M3/M4 script 10/10 (dash, bash, dynamic coreutils under root /debian); dpkg --version and perl -e run.
- Interpreter speed, first measurement (no optimisation yet, machine load about 8): about 250 to 300 million guest instructions/s; native x86 / engine ratio: sieve 12x, sort 9x, sha256 34x, fib 18x; wasm under Node about the same as the native build of the engine.

## Where the translator engineer finds the interfaces
- `docs/LINUX-BINARIES.md` section 2 (in `.worktrees/lx`): decoder API (`bin/lx/rv.h`), CPU state layout (`struct rv_cpu`, fixed offsets), memory access rule (`g_mem`, `g_lo`, `g_span`), system call entry (`lx_syscall()`), soft-float and fast FP (`softfp.h`, `rv_fp.h`).

## Needs from others
- fork stream: a clone primitive (DONE in their tree as SYS_pclone 504; engine side written behind -DLX_HAVE_PCLONE, see log 08:05; remaining request: a live-ranges variant to avoid scanning the 1 GiB window). Original contract (also in docs/LINUX-BINARIES.md when written):
  1. A system call (number of the owner's choosing; Linux `clone` 220 with flags = SIGCHLD is fine) that makes a new process whose wasm memory is a byte copy of the caller's whole linear memory at the moment of the call, with the same module, same mutable globals (in particular `__stack_pointer`), a copy of the descriptor table (shared open files and offsets, as fork does), same cwd, pgid, sid, and close-on-exec flags.
  2. The wasm call stack cannot be copied, so the child must not resume mid-call. Instead the child instance starts by calling a program export (proposal: `__fork_child`), with memory and globals already copied. The engine is at a known point (its system call handler) when it forks; all guest state is in linear memory; `__fork_child` returns the engine to its main loop with the guest's return value 0.
  3. The parent gets the child pid (or -errno). wait4 works on the child as on any process. A child exit should eventually wake a parent blocked in wait4 (already true) and ideally raise SIGCHLD once signals exist.
  4. Cost target: a copy of the used part of memory; the engine's guest window is usually tens of MB mapped but mostly untouched; if the kernel can copy only up to `memory.size`, that is what it gets.
- kernel (and fork stream for signals): see the system call table, to be published in docs/LINUX-BINARIES.md. Most wanted so far: readlinkat/symlinkat/linkat (vfs), fchmod*/fchown* (vfs), faccessat, getsid, real signals and kill delivery, F_DUPFD_CLOEXEC, ppoll is enough for select/poll.
- libc: nothing so far (the engine uses raw `__syscall6` for kernel calls).

## Assumptions and questions for the owners
- Guest architecture riscv64 first (facts for amd64, arm64, riscv64, i386, armhf: table in progress).
- Name `lx` is a placeholder (`LX_NAME` in bin/lx/lx.h).
- Guest root: default `/debian` (the package manager's placeholder) when that directory exists, else `/`; `--root=DIR` or `LX_ROOT` override. Whether Debian files go under their own root or are merged into `/` is open.
- uname seen by the guest: sysname Linux, release `6.12.0-lx`, machine riscv64, host's node name.
- Guest uid: the host's (UC.OS 1000) unless `LX_UID` is set; dpkg needs 0 for real installs. Open: fake root by default inside the Debian root, or not.
- Memory protection: recorded, not enforced per access (cost measurement pending).
- Fork on UC.OS today: emulated (snapshot, run the child until exec or exit, restore the parent). Parent and child do not run at the same time.

## Documentation notes
(Facts the shared documentation should state because of this stream. All in `.worktrees/lx`, uncommitted. Earlier I edited docs/STATUS.md and docs/ARCHITECTURE.md there; those edits are left as they are for the documents stream to reconcile, and everything they say is repeated here.)
- What exists: `bin/lx/`, a UC.OS program (also builds natively) that runs Linux riscv64 (RV64GC) ELF programs: decoder, interpreter (two dispatch modes), IEEE 754 soft-float with host fast paths, ELF loader (static, static-PIE, dynamic via the guest's own ld.so), guest address space in the engine's memory, path translation (guest root), Linux system call layer, signals, fork emulation for UC.OS. Name `lx` is a placeholder (`LX_NAME` in bin/lx/lx.h). Design document: docs/LINUX-BINARIES.md (stream-owned).
- New build flags file: `bin/lx/CFLAGS` = `-mtail-call -ffp-contract=off -fno-math-errno` (the tail-call dispatch needs wasm tail calls: Node 26, Chromium 158 have them).
- STATUS.md "Not built" line about running Linux programs is no longer true: binary emulation exists (in progress). Suggested row: Linux binaries | natively runs Debian 13 busybox, dash, bash, coreutils ls, dpkg --version, apt-get --version, perl -e, python3.13 -c; in UC.OS under Node a busybox script passes 37/37 | `sh bin/lx/tests/run.sh`.
- ARCHITECTURE.md section 14 "Not built ... running Linux binaries": now in progress as an ordinary program (bin/lx), needs nothing new from the kernel; its wishes are in docs/LINUX-BINARIES.md section 7.3.
- DEVELOPMENT.md test table could gain: lx engine | bin/lx/tests/ | native: `sh bin/lx/tests/run.sh` (add `LX_SCRATCH=dir` after `fetch-debian.sh` for Debian binaries); UC.OS: `bin/lx/tests/mkimage.sh` then `node tools/run.mjs --build=B --init=/bin/lx --args="..."` | results below.
- Verified (2026-11-26, native unless stated): fp_test 11.5 million checks 0 failed (soft-float vs x86 FPU, fast paths vs soft-float); decoder vs LLVM disassembler/assembler 59,560 encodings 0 mismatches; path_test 29/29; ops.c differential native vs riscv64 at 5 flag sets identical; insn.c 44/44; sig.c 13/13; M2 busybox script 37/37 native (host fork and emulated fork) and in UC.OS under Node (2.1 s).
- DECISIONS.md candidates (assumptions, owners to confirm): first guest architecture riscv64; name lx; guest root /debian if present else /; uname shown to guests Linux / 6.12.0-lx / riscv64; guest uid = host's unless LX_UID; memory protection recorded not enforced; fork emulated on UC.OS until a clone primitive exists. Open: architecture, root layout, guest uid (dpkg needs 0), threads.
- Measured facts for the architecture question: Debian 13 main binary packages amd64 68,829 / arm64 68,200 / riscv64 66,169 / i386 67,030 / armhf 65,295 (arch-specific 35,135 / 34,506 / 32,474 / 33,336 / 31,601); Ubuntu 26.04 universe arch-specific 33,550 / 32,756 / 30,592 / 3,930 / 29,366. Debian 13 riscv64 binaries are RV64GC (ELF attribute); Ubuntu 26.04 riscv64 binaries are RVA23 (vector etc.). Reproduce: counts from the Packages indices (docs/LINUX-BINARIES.md 2.1), attribute with `llvm-readelf -A`.
- PERFORMANCE.md: interpreter speed numbers pending a quiet machine (rough, under load 8: 250 to 300 million guest instructions/s; 9x to 35x slower than native depending on kernel).

- Update (09:05): green threads exist (bin/lx/sys_thread.c; needed because liblzma's xz decoder always starts a thread, so dpkg-deb and every .deb install need it); natively also verified: dpkg-deb -c/-f, python3 threading, M6 (tests/m6.sh: 7 packages installed by the root's own dpkg with maintainer scripts, all ii). In UC.OS under Node: M1, M2 (37/37 and busybox vi 3/3 in term), M3/M4 (m34 10/10; interactive bash in term 6/6), dpkg --version, perl -e. Chromium 158: bash in term works, m34 9/10 (one pipeline unexplained), speed 2.5-3.5x slower than Node (unexplained). Native suite with ASan+UBSan 23/23.
- Speed facts for PERFORMANCE.md (2026-11-26, load 2.6 to 4.7, noisy; docs/LINUX-BINARIES.md section 5 has the table and how to repeat): engine in UC.OS under Node, switch dispatch: 250 to 380 M guest instructions/s on integer kernels, 45 M on an FP kernel; 7x (sort) to 33x (sha256) slower than native code, 56x on FP. Tail-call dispatch slower than switch under V8 (1.4 to 3x), faster natively (about 10%).

## Log
### 2026-11-26 07:05
Tracking file created by the development stream. The agent keeps it from here on.
### 2026-11-26 07:05
State as above. Package manager figures received (trixie required set, bash, gcc, python3-minimal per arch) for the architecture table.
### 2026-11-26 07:20
- Fixed a decoder bug (double-precision compares mapped to the wrong opcode); found by the native/riscv64 differential test; it was what made busybox awk loop and python fail. Added a decoder test against LLVM's disassembler/assembler: 59,560 encodings, 0 mismatches.
- New guest tests: insn.c 44/44 (fcsr, rounding modes, flags, LR/SC, fence.i on rewritten code), sig.c 13/13 (handlers, masks, sigaltstack, SIGSEGV/SIGILL handlers that fix the context).
- FMA fast path (round-to-odd emulation) added; matches the soft-float reference in fp_test.
- Interpreter now has two dispatch modes (switch, tail-call threaded via musttail / wasm return_call_indirect), same handler source (bin/lx/rv_ops.inc). Speed comparison PENDING a quiet machine (load has been 7 to 13).
- Measured: Ubuntu 26.04 riscv64 binaries are RVA23 (ELF attribute includes v1p0, zba, zbb, zicond, zfa...; busybox-static has 4,895 vector instructions); the engine stops at the first with SIGILL. Debian 13 riscv64 binaries are plain RV64GC.
- docs/LINUX-BINARIES.md rewritten as the full design document (interfaces in section 3, clone contract in 8.1, kernel needs in 7.3); census, speed and system call table sections still marked RESULTS_* (pending runs).
### 2026-11-26 07:46
- In UC.OS under Node (tools/run.mjs), with a small Debian root at /debian in the image (bin/lx/tests/mkimage-debian.sh): M3/M4 script 10/10 (dash, bash, dynamic coreutils with Debian's glibc and ld.so), M2 busybox 37/37, `dpkg --version` and `perl -e` run.
- System call table from real programs and the instruction census are in docs/LINUX-BINARIES.md (sections 7.1 and 2.3). Census sample busybox+bash+libc: distinct mnemonics amd64 405 / arm64 204 / riscv64 175; 99.9% covered by 257 / 105 / 103; .text 3.89 / 3.58 / 2.67 MB.
- Engine keeps a private copy of stderr (coreutils closes fd 2 before exit).
- Speed numbers still pending a load below 3.
### 2026-11-26 07:58
- M4 interactive: Debian bash typed at in UC.OS's terminal emulator (term --fb -e /bin/lx /usr/bin/bash, under tools/shot.mjs): bin/lx/tests/os/interactive.mjs 6/6 (prompt, arithmetic, ls, loop into a pipe, dash inside bash, exit back). Needed two fork-emulation adjustments (read on an empty pipe returns EOF in an emulated child: bash PGRP_PIPE; child's own setpgid/TIOCSPGRP not applied). Documented in docs/LINUX-BINARIES.md section 8.
### 2026-11-26 08:05
Clone primitive (fork stream, SYS_pclone 504): engine side written against the contract, behind `-DLX_HAVE_PCLONE` (off until the trees merge; `hb_fork` returns -ENOSYS without it): bin/lx/host_ucos.c `hb_fork` calls `__syscall1(504, 0)`; bin/lx/sys_proc.c records the clone request in memory (`fork_req`), exports `__fork_child`, which applies the child's half (new sp, tls, CHILD_SETTID, CHILD_CLEARTID), sets the guest result 0, steps past the ecall and enters `lx_main_loop()` (main.c, noreturn). Compiles for wasm with and without the flag; not run (primitive not in this tree). The contract fits section 8.1 point by point. Gaps / requests:
1. Copy cost: the child gets the same memory size, and the engine reserves a 1 GiB guest window (mostly never touched). Zero pages are skipped but still have to be read: about 1 GiB scanned per fork. Wanted: a pclone variant that takes a list of live ranges (as SYS_pmigrate already does): the engine knows exactly which guest pages are mapped. Until then the engine can run with a smaller `--mem` on UC.OS.
2. The engine uses wasm tail calls (`-mtail-call`, return_call_indirect) in its interpreter; that is fine for pclone (no transform), but bin/lx must never get a USE_FORK marker (wasmfork rejects tail calls).
3. Kernel signals now exist: the engine should install kernel handlers that set its `lx_sig_pending` (as the native back end does with host signals) so Ctrl-C, SIGCHLD, SIGWINCH reach guest handlers. To do after the merge.
4. Kernel execve: the engine can replace itself with a UC.OS program (today: spawn + wait + exit). After the merge.
5. SYS_pmigrate could return memory after large guest munmaps (live ranges = engine heap + mapped guest pages). Later.
### 2026-11-26 08:17
- M2 busybox vi in UC.OS's terminal: bin/lx/tests/os/vi.mjs 3/3 (insert, ~ markers, ggdd:wq saves). M1 to M4 now all pass in UC.OS under Node; M5 partly (dpkg --version, perl -e).
### 2026-11-26 08:26
- Green threads (bin/lx/sys_thread.c): clone/clone3 with CLONE_VM now create guest threads inside one engine; futex wait/wake/bitset/requeue/wake_op; switching at futex waits, exits and budget expiry. Found necessary: dpkg-deb -c failed with 'lzma error: Cannot allocate memory' because liblzma's xz decoder always starts a worker thread (every Debian package is xz). Now natively: dpkg-deb -c and -f on Debian's bc .deb work; python3 threading with 4 threads works. Regression: insn 44/44, sig 13/13, ops identical, m2 37/37 and m34 10/10 in both fork modes.
### 2026-11-26 08:40
- Speed (load 2.6 to 4.7, noisy): engine in UC.OS under Node, switch dispatch: about 250 to 380 M guest instructions/s on integer kernels, 45 M on an FP kernel; vs native code: sieve 16.6x, sort 7.1x, sha256 31-33x, float 56x, fib 31x. Natively the engine does 320-520 M instr/s. Tail-call dispatch is 1.4-3x SLOWER than the switch under V8 (about 10% faster natively), so the wasm build defaults to switch. Memory-check variants (none / window / window+protection) not distinguishable above the noise. Table in docs/LINUX-BINARIES.md section 5.
- M6 progress natively: in a Debian root with a dpkg database, dpkg -i installed libgcc-s1, libc6, base-passwd, base-files, debianutils, bc with their maintainer scripts (dpkg -l shows ii; update-passwd wrote /etc/passwd; update-shells wrote /etc/shells; installed bc computes 4*a(1)). Found and fixed: the signal trampoline address survived execve (SIGILL in debianutils postinst).
### 2026-11-26 08:41
- M6 natively: bin/lx/tests/m6.sh, 7 packages (libgcc-s1 libc6 libdebconfclient0 base-passwd base-files debianutils bc) installed by the root's own dpkg with maintainer scripts, all ii, 0 failed. Root pre-unpacked on the host; dependencies forced in a fixed order.
### 2026-11-26 09:08
- Chromium 158 headless: bash in term --fb works; m34 9/10 (one pipeline printf|sort|busybox tr empty in Chromium, passes in Node; not explained). Speed with the engine as init: fib 68.7 ms, sieve 528 ms, sort 869 ms, sha256 12.3 s (2.5-3.5x slower than Node, load 4-5; not explained). Full native suite with ASan+UBSan: 23/23 after fixing one UB (1<<31 in the host signal merge).
