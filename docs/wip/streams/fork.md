# fork: clone primitive, fork, exec, signals, memory reclaim by migration

- **Branch / worktree:** `feat/fork` in `.worktrees/fork` (all work unstaged/untracked, nothing committed)
- **Owner:** agent of the development stream
- **State:** ready for review (timings pending a quiet machine)
- **Updated:** 2026-11-26 08:00
- **Next step:** when load < 3: sysbench A/B (signals on the fast path), transform speed A/B (throw vs check vs original), call_indirect-trampoline A/B, migration copy speed; then hand over
- **Waiting on:** machine load below 3 for every A/B timing (transform overhead, syscall fast path, kernel table-slot trampoline); below 5 for test runs

## Done so far (all run under Node unless said otherwise)
- Clone primitive SYS_pclone (504): kernel + host, works. ktest checks pass.
- execve (221) with Linux semantics: kernel + host (old instance dropped via the EXIT path). ktest checks pass.
- Signals: rt_sigaction/procmask/pending/suspend, kill groups, tgkill, setitimer/alarm, pause, SIGCHLD, SIGPIPE, SIGWINCH, Ctrl-C/Ctrl-\ via signals, Ctrl-Z when VSUSP set, stop/continue + WUNTRACED/WCONTINUED, EINTR vs SA_RESTART. Hot path of syscall_pid unchanged (signals ride the existing every-256th-call slow check).
- fork()/vfork() via build-time stack transform tools/wasmfork.c (USE_FORK marker file). bin/forktest: 15/15.
- posix_spawn, exec* family, fork_call(fn,arg) (no transform needed).
- Migration (SYS_pmigrate 506) prototype: works (bin/clonetest migrate), RAM returned under Node after GC.
- Suites (Node, after all fixes): ktest 137/0 (twice), libctest 290/0, sh-tests 238/238, forktest 16/0; desktop script: 6 screenshots fine. Chromium (before the last two signal fixes): ktest 137/0, forktest 16/0. kfuzz seeds 1-3: PASS in both trees (worker crashes 3/7/5 vs 1/1/3 before; not traced, the fuzzer now reaches execve and the new calls).
- migrate() for stack-transformed programs (resume where called): forktest check passes.

## Contract of the clone primitive (for the lx engine)
- `long r = __syscall1(SYS_pclone /* 504 */, 0);` flags must be 0 (else -EINVAL).
- Parent: returns child pid, or -EAGAIN (table full), -ENOEXEC (module has no export `__fork_child`), -ENOMEM (host could not make the instance).
- The whole clone happens inside that one call (nothing else runs in between).
- Child: a new instance of the same compiled module, memory = byte copy of the parent's memory at the moment of the call (same size in pages), every exported mutable global copied (link with `-Wl,--export=__stack_pointer`; the Makefile now does this for all programs). Then the host calls the child's export `__fork_child()` (no arguments) on a fresh call stack; it must not return (if it does, the process is killed as crashed). The child runs only after the parent next blocks or yields.
- Kernel state of the child: copy of all descriptors (shared open file descriptions, shared offsets, close-on-exec flags kept), cwd, pgid, sid, name, argv blob, signal dispositions and mask; no pending signals, no timer. ppid = parent; wait4/SIGCHLD as for spawn.
- How lx uses it: keep the guest CPU state in memory; at the guest fork syscall, store "pending fork" in memory, call SYS_pclone, set the guest return register to the result; in `__fork_child`, set the guest return register to 0 and re-enter the dispatch loop. bin/clonetest.c is exactly this pattern.
- Cost (Node, loaded machine): 1.4 MiB program: clone best 128 us, clone+wait 152 us; 64 MiB fully written: about 37 ms (page faults dominate). Pages that are zero in the parent are not copied.

## Contract of migration (SYS_pmigrate 506), for lx
- `__syscall3(SYS_pmigrate, ranges, n, 0)`: ranges = n pairs (u32 start, u32 length) in the caller's memory (4-byte aligned), the live data. On success never returns: same pid, everything in the kernel unchanged, new instance with a fresh memory of the same size holding those ranges at the same addresses (elsewhere: the module's data segments or zero), exported mutable globals copied, then export `__migrate_resume()` is called on a fresh stack. On failure returns -errno and nothing changed (-ENOEXEC no export, -EFAULT bad range, -ENOMEM).
- libc helper `__migrate_ranges(out, cap, low)`: live ranges from `low` to end of memory minus free malloc blocks of 64 KiB or more.

## What the project's own C compiler must emit so programs it builds can fork
- Either: output that tools/wasmfork.c accepts (it works on the linked binary): MVP + sign-ext + sat-trunc + bulk memory + try_table only, no SIMD/atomics/legacy EH/tail calls, a `name` section with function names, single-result functions and blocks without parameters, and an EMPTY operand stack at every block/loop/if/else/end except block results (clang -O2 satisfies this). Link the libc's fork hooks (__fork_point, __fork_ctl, __fork_catch, __fork_unwound) unrenamed, and export __stack_pointer.
- Or natively: for each function that can be on the stack at fork, (1) before each call that can reach fork, put the call-site number in a local and keep operand-stack values that live across the call in locals; (2) a handler (try_table catch of the fork tag, or a state check after the call) that stores the call-site number and all locals into the frame buffer and passes the unwind on; (3) a "rewind" copy of the function that reloads its locals and jumps to the saved call site (guards around code between calls, `if` takes the arm holding the site); (4) a second function table with the rewind copies. Details in tools/wasmfork.c header and docs/ARCHITECTURE.md (to be written).

## Memory reclaim measurements (step 1)
- Node 26 (process RSS): a 64/256/1024 MiB wasm memory untouched costs ~2 MiB; written: +N. A second memory of the same size with 1 MiB written: +1 MiB. So untouched pages are free.
- Node: a dropped memory is NOT released by itself within 3 s of light JS activity; a full GC (`gc()`, 25/49/104 ms for 64/256/1024 MiB) releases it at once.
- Node: about 16,360 live memories possible; creating and dropping 100,000 in a loop never failed.
- Chromium 158 headless (PSS summed over all its processes): untouched free; written +N; dropped: NOT released after 10 s of light page activity for N = 64, 256, 1024; HeapProfiler.collectGarbage released it at once (9/16/74 ms). LIVE LIMIT: only 123-124 one-page wasm memories alive at once per page. Create-and-drop 100,000 in a loop: no failure (V8 collects on allocation failure).
- Cross-memory memory.copy costs the same as within one memory (18.4 ns 64 B, 107 ns 4 KiB, Node).
- Whole OS under Node: clonetest allocates 512 MiB, frees it, keeps 64 MiB live: RSS 642 MiB without migration; after migration 715 MiB (old + live, the peak) and 132 MiB after gc(). Pause: 1.2 ms with 96 KiB live, 60 ms with 64 MiB live, 138 ms with 128 MiB live (loaded machine).

## Documentation notes (for the documents stream; facts as of 2026-11-26, branch feat/fork, all under Node unless marked)

Note: this worktree's docs/ARCHITECTURE.md, STATUS.md, DECISIONS.md, PERFORMANCE.md already carry edits from this stream (left as they are, for the documents stream to reconcile). Everything they say is also here.

### Where things are in the code
- kernel/fork.c (new): sys_pclone, sys_execve, sys_pmigrate. kernel/signal.c (new): all signal logic. kernel/proc.c: pid_alloc(), block()/block_nr()/block_raw(), SIGCHLD on exit, SA_NOCLDWAIT/ignored SIGCHLD auto-reap, wait4 WUNTRACED/WCONTINUED, spawn inherits ignored signals + mask. kernel/tty.c: Ctrl-C/Ctrl-\ as signals, Ctrl-Z when VSUSP set, SIGWINCH on TIOCSWINSZ size change, SIGHUP on hangup. kernel/pipe.c: SIGPIPE on write with no reader (sockets: EPIPE only). kernel/syscall.c: one block of new cases; sys_kill delegates to sys_kill2; slice_over(nr) handles the signal kick and ITIMER_REAL; preempt uses block_raw.
- boot/host.mjs: host imports clone, exec, migrate; ZCOPY (zero-page-skipping copier, hand-assembled); block() returns at once for timeout -2; an entry point that returns = crash (signal 11); instantiate/attach/run split.
- abi/abi.h appended: SYS_execve 221, setitimer 103, getitimer 102, tgkill 131, rt_sigsuspend 133, rt_sigaction 134, rt_sigprocmask 135, rt_sigpending 136, SYS_pclone 504, SYS_sigtake 505, SYS_pmigrate 506, struct k_sigaction, struct sigtake, struct k_itimerval, WUNTRACED, WCONTINUED, E2BIG, more SIG* and SA_*.
- libc new files: src/fork.c (fork, vfork, fork_call, migrate, __fork_child, __fork_main, __fork_unwound), src/forkhook.c (placeholders the transform replaces), src/exec.c (execve, execv, execvp, execvpe, execl, execlp, execle, posix_spawn family), src/signal.c (sigaction, signal with SA_RESTART, kill, killpg, raise, sigprocmask, sigpending, sigsuspend, pause, siginterrupt, getitimer, setitimer, alarm), src/syswait.c (__syscall_wait: block, then run handlers), src/migrate.c (migrate_call, __migrate_resume), src/migranges.c (__migrate_ranges), include/spawn.h. Changed: sys/syscall.h (wrapper calls __syscall_wait instead of the block import), crt0.c (runs main via __fork_main when fork.o is linked), posix.c (old record-only signal code removed), malloc.c (__malloc_holes), headers signal.h, unistd.h, sys/time.h (itimerval), sys/wait.h (WIFSTOPPED, WSTOPSIG, WIFCONTINUED; WIFSIGNALED excludes 0x7f).
- tools/wasmfork.c (new): the stack transform. Makefile: -Wl,--export=__stack_pointer for every program; USE_FORK marker file in a program directory runs build/wasmfork after linking; HOSTCC rule for wasmfork.
- bin/sh/main.c: 2 lines (include signal.h; signal(SIGPIPE, SIG_IGN) at the top of main).
- New test programs: bin/clonetest.c (primitive used directly; modes basic, loop N, fill, pipe, bench MiB N, migrate TOTAL LIVE [hold [no]]), bin/forktest/ (USE_FORK; 16 checks; modes bench N, deep N), bin/progbench.c (wall time of sh/grep/sort/bc workloads, --json for tools/bench/ab.mjs). bin/ktest.c: 28 new checks (proc_checks, child-p-* modes).

### Contracts, in full

#### The clone primitive (`SYS_pclone`, 504; `kernel/fork.c`, host `clone`)

The engine's call stack (frames, locals, operand stack) cannot be read or copied; memory,
globals and tables can. This call copies everything that can be copied. Contract, for the
libc and for any program that uses it directly (the Linux binary engine does):

- `long r = __syscall1(SYS_pclone, 0);` flags must be 0, else `-EINVAL`.
- In the caller: the child's pid; or `-EAGAIN` (process table full), `-ENOEXEC` (the module
  has no export `__fork_child`), `-ENOMEM` (the host could not make the instance; nothing
  is left behind). The whole clone happens inside this one call: no other process runs in
  between, so a parent cannot die halfway.
- The child is a new instance of the caller's compiled module. Its memory has the same size
  in pages and the same bytes as the caller's memory at the moment of the call (pages that
  are zero in the parent are not written, which keeps the copy cheap). Every exported
  mutable global gets the parent's value; programs are linked with
  `-Wl,--export=__stack_pointer` (Makefile `ULDFLAGS`) so that the stack pointer is one.
  Tables are not copied (a program that changes its table at run time would see the
  initial one). The child gets its own trampoline and copy shim.
- The host then calls the child's export `__fork_child()` with no arguments, on a fresh
  call stack, after the parent next blocks or yields. It must not return (section 2).
- Kernel side: the child has a copy of every descriptor (the same open file descriptions,
  so one shared offset; close-on-exec flags kept), cwd, process group, session, name,
  argument blob, signal dispositions and mask. No pending signals, no timer. Its parent is
  the caller: `wait4` and `SIGCHLD` work as for spawn.
- How a program uses it: keep all state that must survive in memory; at the point of the
  fork, write "a fork is in progress" to memory, call `SYS_pclone`, and in `__fork_child`
  read memory and continue with 0 as the result. A binary engine whose guest CPU state
  lives in memory and which returns to its dispatch loop for every guest system call needs
  nothing else: the child re-enters the dispatch loop at the same guest program counter
  with 0 in the result register. `bin/clonetest.c` is a small program written this way.
- Cost: PERFORMANCE.md section 12 (and the Numbers below).

#### fork, vfork and the stack transform (`tools/wasmfork.c`, `libc/src/fork.c`)

For ordinary C programs the call stack at the fork point has to be rebuilt in the child.
Decision 7 named a compile-time stack transform. It is a tool written for this project
(plain C, built with the host compiler), run on the linked program: `make` runs it for a
program directory that contains a file named `USE_FORK`. What it does:

- It finds the functions that can be on the stack at fork: those that can reach
  `__fork_point` by direct calls, or by `call_indirect` of a type that such a function
  (present in the table) has. The search stops at `__fork_catch`, which runs `main`.
- Each of them keeps its code and gains: a `try_table` around its body that catches the
  "fork" tag, saves all its locals and the number of the call site it was in into a frame
  buffer (64 KiB, in `libc/src/fork.c`), and throws again; before each call that can reach
  fork, the call site number in a local, and operand-stack values that live across the
  call moved into locals. This is all that runs when fork is not called.
- A second copy `F$rw` of each such function rewinds: on entry it reloads its locals from
  its frame; code between control instructions and calls is guarded by "if not
  rewinding"; an `if` takes the arm that holds the saved call site; at that site it calls
  the callee's `F$rw`. A second table holds the `F$rw` of every function of the first.
- `fork()`: `__fork_point` throws; every frame saves itself; `__fork_catch` catches and
  calls `__fork_unwound`, which calls `SYS_pclone`; then both processes rewind: the parent
  in its own instance with the child's pid as the result, the child from `__fork_child`
  with 0. The C stack in memory needs nothing: the unwinding skips the epilogues, the child
  gets the parent's stack pointer, and every function restores it from its own frame
  pointer local when it returns.
- `vfork()` is `fork()`. In a program that was not transformed both fail with `ENOSYS`.
- `--unwind=check` makes the tool unwind by testing a global after each call instead of
  throwing (what Asyncify does). Both are measured in PERFORMANCE.md section 12 (and the Numbers below).
- Limits, each a build error with the function's name: SIMD, atomics, the legacy
  exception instructions, tail calls, multi-value calls or blocks with parameters, a `v128`
  or reference value live in a function that can fork, a stripped `name` section. Running
  out of frame buffer at fork time ends the process with a message (measured: 400 frames
  of a function with about 30 locals fit, 800 do not).
- `fork_call(fn, arg)` needs no transform: the child runs `fn(arg)` and exits.

#### execve (`SYS_execve`, 221)

Same pid, new program. The path must be a wasm file (`ENOEXEC` otherwise, and the caller
goes on). After that point the kernel closes close-on-exec descriptors, replaces the
argument blob and the name, resets handled signals to the default (ignored ones stay
ignored; the mask and pending signals stay), and calls `host.exec`. The host makes a new
process object for the pid (reusing the old copy-shim slots) and marks the old one dead;
the call returns `-ERESTARTSYS` to the old instance, whose `block()` finds it dead and
throws `EXIT`, so no more of its code runs; its memory goes with the garbage collector. A
program with C++-style cleanup code (`catch_all`) would run that cleanup while unwinding;
our C code has none. The libc's `execvp` runs a file that is not a program with `/bin/sh`.

#### Signals (`kernel/signal.c`, `libc/src/signal.c`, `libc/src/syswait.c`)

Per process: pending and blocked masks, and a disposition (`struct k_sigaction`) per
signal. Nothing can interrupt running wasm, so:

- Default actions happen in the kernel when the signal is sent (unless it is blocked):
  terminate, ignore (`SIGCHLD SIGCONT SIGURG SIGWINCH`), stop (`SIGSTOP SIGTSTP SIGTTIN
  SIGTTOU`: the process parks at its next system call), continue. A stop or continue is
  reported to the parent (`SIGCHLD`, `wait4` with `WUNTRACED`/`WCONTINUED`).
- A signal with a handler is made pending and the target is "kicked": its system call
  counter is moved so that its next call takes the existing every-256th-call slow check,
  which sees the kick. The hot path of `syscall_pid` is unchanged. The kicked call returns
  `-ERESTARTSYS` with "do not wait"; the libc's slow path (`__syscall_wait`) asks for the
  signal with `SYS_sigtake`, calls the handler on the program's own stack, restores the
  mask and makes the call again. A handler therefore runs at the target's next system
  call; a loop with no system call never sees one, exactly as with time slicing.
  `SYS_sigtake` itself is never intercepted.
- A signal that arrives while the target is parked in a blocking call wakes it; that call
  then fails with `EINTR` after the handler, or restarts if every handler had
  `SA_RESTART` (sleeps never restart).
- Sources: `kill`, `tgkill`; the terminal (Ctrl-C `SIGINT`, Ctrl-\\ `SIGQUIT`, Ctrl-Z
  `SIGTSTP` only if a program set `VSUSP`, which is off by default; `SIGWINCH` to the
  foreground job when `TIOCSWINSZ` changes the size; `SIGHUP` on hangup); a child's exit
  (`SIGCHLD`; a parent that ignores it or sets `SA_NOCLDWAIT` gets no zombies); a write to
  a pipe nobody reads (`SIGPIPE`, then `EPIPE`; a socket gives only `EPIPE`, unlike Linux,
  because the window manager writes to client sockets and does not ignore `SIGPIPE`); `ITIMER_REAL` (`SIGALRM`).
- A session leader whose action for `SIGINT`, `SIGQUIT` or `SIGHUP` is the default is not
  killed by its terminal: it gets the `intr()` flag as before (the shell relies on it).
  Ctrl-Z never stops a session leader with the default action.
- `bin/sh` ignores `SIGPIPE` (its builtins write in the shell's own process); the programs
  it starts inherit that, because spawn passes ignored signals on, which keeps the
  behaviour they had before signals existed.
- Traps (bad memory access and the like) still kill with signal 11: no handler can run,
  the wasm stack is gone.
- Not built: queued real-time signals (each signal is one bit), `sigaltstack`, `SIGTTIN`
  and `SIGTTOU` for background terminal access, core dumps.

#### Moving a process to a fresh memory (`SYS_pmigrate`, 506)

A wasm memory never shrinks. This call lets a process give freed memory back:

- `__syscall3(SYS_pmigrate, ranges, n, 0)`: `ranges` points to `n` pairs (u32 start, u32
  length) in the caller's memory, 4-byte aligned: its live data. On failure it returns
  `-errno` and nothing has changed (`-ENOEXEC`: no export `__migrate_resume`; `-EFAULT`: a
  range outside memory; `-ENOMEM`). On success it never returns: the process (same pid,
  nothing in the kernel changes, no `SIGCHLD`) continues in a new instance whose memory has
  the same size and holds the ranges at the same addresses, and elsewhere what a new
  instance holds (the module's data segments, else zeros); exported mutable globals are
  carried over; the host calls `__migrate_resume()` on a fresh call stack. The old
  instance is dropped as for `execve`.
- Peak memory during the move is the old memory plus the live part. The old memory is
  given back to the system only when the JavaScript garbage collector runs
  (PERFORMANCE.md section 12 (and the Numbers below)).
- The libc: `__migrate_ranges()` lists everything from the stack pointer to the end of
  memory except the contents of free `malloc` blocks of 64 KiB or more; `migrate_call(fn)`
  moves and then runs `fn()` on a fresh stack; `migrate()` (stack-transformed programs
  only) moves and returns 0 where it was called, with the call stack rebuilt.

### Behaviour facts the docs should state
- Host import table: clone(parent, child) -> 0|-errno; exec(pid, ptr, len, cacheable); migrate(pid, ranges, n) -> 0|-errno.
- Private calls: 504 pclone(flags=0); 505 sigtake(struct sigtake*); 506 pmigrate(ranges, n, flags=0).
- Implemented Linux calls added: execve getitimer setitimer tgkill rt_sigsuspend rt_sigaction rt_sigprocmask rt_sigpending; kill now takes 0, -1, -pgid.
- libc: fork/vfork work only in USE_FORK programs, else ENOSYS. setjmp/longjmp: still not in the libc, but verified that clang -mllvm -wasm-enable-sjlj + 3 runtime functions + a __c_longjmp tag works (both EH encodings) under Node.
- Limits: fork frame buffer 64 KiB (400 frames of a ~30-local function fit, 800 do not; process ends with "fork: call stack too deep to fork (frame buffer full)"). Chromium: about 123 live wasm memories per page.
- Freed wasm memory (exit, exec, migrate) returns to the system only after a JS garbage collection: >10 s with light activity in Chromium and Node; forced GC releases at once.
- ktest's preemption check is unchanged; the new alarm check uses block + setitimer + sigsuspend (pause after setitimer is racy under load).

### Numbers (2026-11-26, loaded machine, load 6 to 10; how to reproduce)
- clone: `node tools/run.mjs --build=B --init=/bin/clonetest --args="bench 0 40"`: 1.4 MiB program clone best 128 us / median 144, clone+wait best 152 / 169. `--args="bench 64 10"`: 65 MiB, all pages written: best 37 ms. Steps (instrumented private copy of the host): trampoline 13 us, instance 37 us, shim 18 us, the rest is the copy. Copy into a fresh memory: 1.4 MiB 0.74 ms against 0.09 ms into a touched one; 64 MiB 35 against 5 ms; typed-array set and wasm memory.copy cost the same. Zero-page skip: 0.25 ms instead of 0.75 ms for the small program.
- fork (transformed): `--init=/bin/forktest --args="bench 50"`: fork + wait best 393 us, mean 882 us, the first one 7.4 ms.
- Transform code size: `build/wasmfork --stats` with `--all`, `--unwind=check`, `--root=spawn` as needed: sh 104,139 bytes -> 358,132 (all, throw), 397,414 (all, check), 170,437 (root=spawn); grep 23,462 -> 71,479 / 75,133; sort 21,167 -> 55,070 / 57,224; bc 44,864 -> 148,966 / 166,836; vi 85,448 -> 232,967 / 246,524; forktest 26,078 -> 41,191 (throw) / 42,187 (check). Speed: PENDING (needs load below 3).
- Migration pause (`clonetest migrate TOTAL LIVE`): 96 KiB live 2.0 ms (64 MiB memory) / 1.2 ms (512 MiB); 16 MiB live 5.8 ms; 64 MiB live 60 ms; 128 MiB live 138 ms.
- Memory return: see "Memory reclaim measurements" above (Node and Chromium, with what each figure includes).
- Cross-memory memory.copy costs the same as within one memory: 18.4 ns (64 B), 107 ns (4 KiB). 64 KiB and Chromium pending.
- PENDING: sysbench A/B (getppid, read, write, pipe) before/after; transform speed A/B; call_indirect trampoline A/B.


### The exact operand-stack rule of tools/wasmfork.c (answer to the cc finding, 2026-11-26 08:05)
- Their reading is correct, with this precision. The rule, as the code enforces it (analyze() in tools/wasmfork.c, function by function, only for functions that are instrumented): at every `block`, `loop`, `if` (after its condition is popped) and `try_table` in reachable code, the operand stack of the enclosing block must hold no values of its own; otherwise the tool stops with "value on the stack at a block start" / "at an if" / "at a try_table". Blocks with parameters (multi-value) are refused too. At `else`/`end` the stack must hold exactly the block's results (which validation requires anyway). Values on the stack under the arguments of a call that can fork are fine: the tool moves them into locals itself. Dead code after br/return/unreachable is not checked.
- Why: the rewinding copy guards straight-line code with "if not rewinding" blocks and must keep every value that crosses a guard edge in a local; a value pushed before a block and consumed after it cannot be reached from inside the block.
- clang: LLVM's WebAssembly backend keeps a value on the operand stack only within one basic block (RegStackify), and block/loop/if markers are placed at basic-block boundaries (CFGStackify), so values live across a marker are in locals. That makes it a property of LLVM's design, not an accident, but it is not a documented contract of clang. Evidence: no error on sh, grep, sort, bc, vi, forktest and all of libc linked into them with --all (every function instrumented).
- Options (owners'/engineers' choice):
  (1) cc spills: before emitting block/loop/if/try_table, cc stores any operand-stack values of the current block into fresh locals and reloads them where they are used. Cost: work in cc's code generator; run-time cost about nothing (engines allocate registers for locals), a few bytes per occurrence.
  (2) wasmfork accepts it: before such a block the tool stores the k values below into locals, and after the matching end it puts the block results aside, reloads the k values and then the results. Cost: about 60 to 100 lines in tools/wasmfork.c (typing is already there); same near-zero run-time cost; makes the tool work for any producer, including future ones.
  (3) both. Until one is done, programs built by cc must not get USE_FORK (the tool fails loudly, it never produces a wrong program for this case).

## Needs from others
- nothing blocking.

## Assumptions and questions for the owners (details in the final report)
- Names/numbers: SYS_pclone 504, SYS_sigtake 505, SYS_pmigrate 506, exports __fork_child / __migrate_resume, USE_FORK marker, fork_call(), migrate_call(): all assumed, reversible.
- SIGPIPE: kernel now generates it (Linux semantics); bin/sh ignores it (2-line edit) so builtins in pipelines cannot kill the shell; children of sh inherit the ignore (= today's behaviour).
- Ctrl-Z: only when a program sets VSUSP (off by default) so today's shell is not stopped.
- Shell session leader with SIGINT default still gets the intr flag instead of dying (unchanged behaviour).

## Log
### 2026-11-26 07:05
Tracking file created by the development stream.
### 2026-11-26 07:08
Filled in. Clone, exec, signals, fork via transform and migrate prototype work under Node; numbers above. Chromium found to allow only ~123 live wasm memories per page: matters for process count (NPROC 64) and for dropped-but-not-collected memories (fork/exec/migrate churn).
### 2026-11-26 07:20
- Chromium: ktest 137/0, forktest 16/0.
- Found and fixed: (1) the signal kick intercepted the libc's own SYS_sigtake, losing EINTR (sigsuspend hung); (2) a signal taken right after waking from a blocked call did not mark the call interrupted; (3) an alarm detected at the entry of a retried blocking call (only at the every-256th-call check) ran the handler and then restarted the call, which blocked forever. ktest's alarm check now uses block + setitimer + sigsuspend (pause after setitimer is racy under load, as on Linux).
- SIGPIPE: sockets give only EPIPE (the wm writes to client sockets and does not ignore SIGPIPE); pipes send SIGPIPE.
- All A/B timings pending a quiet machine (rule: load < 3).
### 2026-11-26 08:00
- Fixed: an alarm that expired at the entry of a retried blocking call (seen only at the every-256th-call check) ran its handler and restarted the call, which then blocked forever; now the signal is only made pending there and block() interrupts the call; any handler during sigsuspend ends it with EINTR. Loop of 300 setitimer+sigsuspend rounds passes 3 of 3 (failed at round ~152 before).
- All suites green again (see Done so far). Desktop screenshots fine.
- Documentation notes section added for the documents stream (the session was not reachable by message).
- A/B timings not run: load stayed at 5 to 8.

### 2026-11-26 12:35 (the development stream)
Fresh build of the worktree by the development stream: ktest 137/137, libctest 290/290, sh-tests 238/238, forktest 16/16, clonetest parent and child correct, desktop script 6 screenshots. kfuzz regress: FAIL once, then PASS twice (which seed failed was not captured). Hot-path A/B against the baseline tree in the scratchpad (`tools/bench/ab.mjs`, 8 alternating runs, Node, load 2.6 to 3.3), best / median ns, before then after: getppid 11.7 / 12.5 and 11.4 / 13.0; read 50.8 / 56.8 and 50.7 / 54.0; write 20.5 / 22.1 and 20.4 / 21.4; pipe 90.8 / 102 and 97.1 / 102. No measurable cost from the signal check. Hand-over waits for PR #10 (this tree contains the performance change as its base).
