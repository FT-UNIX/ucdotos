# PR #81 signals, WASM-fit reviewer (rev/signals 22464d3), 2026-12-04
1. MEDIUM measured: in_sigsuspend / sig_saved_mask per process; a handler that interrupted sigsuspend and calls ppoll with a mask restores the outer mask early: SIGALRM left unblocked after sigsuspend returns. syscall.c:134, signal.c:518, signal.c:340. Fix: carry saved mask + flag with the delivery (like the deadline).
2. MEDIUM measured: nanosleep now EINTRs after SA_RESTART handlers, but libc drops rem and sleep() returns 0 (sleep(2) cut at 200 ms returned 0; rem not written). syscall.c:101, libc/src/unistd.c:61,63. Fix: pass rem, left_uaddr, sleep returns seconds left.
3. LOW-MED measured: tkill/tgkill of an RT signal with full quota returns 0 and drops it (Linux EAGAIN). signal.c:573 uses void sig_send. Fix: sig_send_info and return result.
4. LOW-MED measured (Node): short timeouts: 0.1/1 ms -> 1.11 ms, 1.5 ms -> 2.23 ms (early timer + second park), Chromium ~4.2 ms per round. signal.c:564, boot/host.mjs:423. Fix: ceil the delay, short tail via message path.
5. LOW: sigtest, sigbench, sigbenchf (~136 KB) land in the system image; need TEST_PROGS under #78.
6. LOW: RT queue one kmalloc per entry (48 B), 48 KiB/uid peak, 3 MiB machine worst case; uq_count scans 64 slots; drain O(n^2). Option: slab + per-signal counts.
7. LOW: sigtake skipping the slice check can defer slice/alarm check by 256 calls; raw SYS_sigtake loop never preempted. syscall.c:345.
8. LOW: libc sigaltstack sound in WASM, but: alt stack has no guard; sigaltstack is compatibility only in WASM (traps, not SIGSEGV); on_alt flag breaks with future longjmp, infer from __stack_pointer.
9. LOW: undocumented deviations: ucontext field order; SI_QUEUE pid/uid sender-filled; extra sigtake round trip in libc sigqueue; sigtimedwait returns EINTR when awaited + handled signals both pending (Linux returns awaited); stopped-waiter wake untested.
Fine: siginfo layout, abi shared, i32 limits ok, hot dispatch untouched, restart redo cheap and keeps deadline, sigbench plausible, lifetimes on exit/exec/fork.
