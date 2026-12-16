# PR #79 memory, WASM-fit reviewer (rev/memory 5a32e4b), 2026-12-04. Probe mem-b/bin/mmrev.c; bench scratch/zf.mjs, zf.c
1. HIGH measured: study's fork cost wrong (memory.md 3.4, D9, 10.5, STATUS row, PR text): host.clone uses ZCOPY (host.mjs:74-100,:338, since #40), copies only non-zero 4 KiB pages: 256 MiB with 8 MiB touched -> 20-43 ms, +8-10 MiB (bench's plain memory.copy: 154 ms, +256 MiB). Remove STATUS row, fix 3.4 and bench label; D2 B no longer blocked.
2. HIGH design measured: DONTNEED should scan-then-zero (ZCOPY technique): 256 MiB untouched plain fill 147 ms +256 MiB vs scan 27.8 ms +0. In UC.OS madvise(DONTNEED) 256 MiB = 152 ms in one kernel entry, no yield. Fix: SHIM export z(udst,len); split long ranges across entries (-ERESTARTSYS with progress). Removes zeros[64K].
3. MEDIUM read: "touched since grown" map (D2, 10.1, 10.6) impossible (programs write without kernel); keep mincore "all resident", document.
4. MEDIUM read: RLIMIT_AS via routing memory.grow is cooperative only; enforce with the memory's declared maximum (--import-memory, host sets maximum at exec/clone like arenaNew maxPages); also prerequisite for shared memory/Workers. setrlimit lowering effective at next exec.
5. MEDIUM measured: 10.11 address 0 wrong (EFAULT not zeroing); NORMAL/mincore/msync/mlock at 0 return 0 (Linux ENOMEM). Fix: page 0 unmapped in mapped()/mapped_prefix() (mm.c:20-28).
6. MEDIUM read: under #78 tools/bench/malloc/run.sh (and vmalloc) need $B/test/initrd.tar; mmtest to TEST_PROGS; test.sh --build=$B/test; CLAUDE.md row.
7. LOW: memory-state.md: private path line 91, session housekeeping section 6, stale vs #73 (arenas keep holes, 512 MiB cap); memory.md 3.10 proposes what #73 built; STATUS "branch, not merged" goes stale.
8. LOW: DONTFORK success but child gets range (documented; truthful option: clone skips ranges); RLIMIT_MEMLOCK unchecked (documented).
9. LOW: malloc-bins.c end wraps at 4 GiB; calloc memsets fresh memory.
Size: kernel +992 B (gz +391); no per-call/per-process alloc; mman.o 777 B; mmtest 32 KB in image.
Directions: back D1 B (limits via memory maximum), D2 segfit/freelist not buddy, D3 keep 64 KiB, D4 B (trim via migration) + watch memory.discard, D5 B, D6 A, D7 A, D8 B; D9 mostly done by ZCOPY; don't back 10.13.
Fine: numbers, i32 handling, check order, posix_madvise, membarrier, mincore speed, mmtest 64/64, wasm-memory.mjs facts.
