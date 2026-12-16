# UC.OS against WASM as the machine: audit of everything that touches the kernel

Asked by the owner on 2026-12-04, through the development stream. Written by the optimization stream. This is a read-only audit: it changes nothing in the tree. It lists findings and options, with no recommendation.

- **Tree:** main 28d5f5c, read in my copy opt-main74. Measured in opt-wfit, which is that tree plus one measuring program, `bin/wfit.c`.
- **Image:** the system image as main builds it, because #78 (the test image split) is not merged.
- **Method:** five read-only passes over the code, one per area, then my own check of the key claims.
  - Each finding is marked [M] (measured here), [V] (seen in the code) or [I] (inferred, not measured).
  - Timing: 3 runs in Node and 3 in Chromium, under the bench lock, load 2.7 to 3.5. Single figures are the median.
  - The runner is opt-size/build-tmp/scripts/wfit-run.sh. Raw output is in opt-size/build-tmp/t2/wfit/.

## What already fits

These parts already match WASM well:

- **System call hot path [V]:** one compare plus two wasm-to-wasm calls, with no JavaScript. getppid costs 21 ns in Chromium and 69 ns in Node [M].
- **Memory growth [V]:** needs no host notification. The copy shim reads memory.size on every copy.
- **Copies inside the kernel [V]:** memcpy, memmove and memset are single memory.copy and memory.fill instructions (lib/mem.s). libc has a short-copy path below 16 bytes (lib/umem.s).
- **Framebuffer upload [V]:** putImageData reads a view of kernel memory directly, with no JavaScript copy, limited to the damaged box.
- **Pipes and sockets [V]:** each copy moves at most two segments.
- **Process limit [V]:** the limit of 64 matches a u64 wait mask. Scans over 64 slots are cheap next to a spawn.
- **Programs that block instead of polling [V]:** wm (poll with no timeout, damage-based compositing), term (poll, 64 KiB reads, parsing capped at 8 ms), bar, launcher, and coreutils with 64 KiB buffers.
- **lx as a separate layer [V]:** lx sits on top as an ordinary program. The kernel has no lx code.

## Findings, most costly first

### 1. The time slice is counted in calls, not in time [M]

- **Where:**
  - kernel/syscall.c:356 reads the clock only on every 256th call.
  - slice_over (syscall.c:337) starts the slice at the first check after a resume, not at the resume itself. A fresh turn therefore lasts about 2 x 256 calls before preemption can happen.
- **Measured:** the longest gap between Chromium frames while a program computes between cheap calls (wfit stall).

  | Work between calls | Longest frame gap (3 runs) |
  |---|---|
  | 1 ms | 372 / 485 / 501 ms |
  | 0.1 ms | 53 / 54 / 67 ms |

  Both match about 512 calls of work. The 8 ms slice holds only for programs that make a call at least every 16 µs or so.
- **Who is hit [V, cost I]:**
  - sha256sum, gzip and tar make one call per 64 KiB block.
  - sort and diff make no call while sorting.
  - lx checks once per 4,000 guest instructions.
  - libweb's yield exists because of this.
- **Fit:** on hardware a timer interrupt hides this. Here preemption exists only at call boundaries, so the boundary check has to be cheap and based on time.
- **Options:**
  - (a) Start the slice at resume time. The host already passes resumed_at to proc_resumed (proc.c:215). This halves the worst case.
  - (b) Read the clock on every call that reaches syscall_slow, since those already cost 100 ns or more. Keep the counter only for the four hot calls.
  - (c) Weight the counter by call class.
  - (d) A libc yield_if_due() that long loops call. This needs (2) to give it a real meaning.
  - (e) The worker-process model (docs/WORKER-PROCESSES.md).

### 2. Short sleeps fall into the host's timer clamp; the kernel's own yield does not [M]

- **Where [V]:**
  - Preemption parks through block_raw(0), which the host serves with a MessageChannel message: no clamp (host.mjs:422).
  - Any timeout above 0 goes to setTimeout (host.mjs:423), and so does the kernel's own timer (host.mjs:281, timer.c:20). A 1 ns sleep becomes block(1e-6), so it takes the setTimeout path.
- **Measured** (time per call):

  | Call | Node | Chromium |
  |---|---|---|
  | nanosleep 1 ns | 1,147 us | 4,204 us |
  | usleep(100) | 1,135 us | 4,228 us |
  | usleep(1000) | 1,134 us | 4,187 us |

  In Chromium, 1 ns, 0.1 ms and 1 ms all take 4.2 ms. The resolution comes from the browser's nesting counter, not from the kernel.
- **Effects:**
  - The libweb yield costs 27% on a 50k-node page in Chromium; the yield-choice runs cover that.
  - A loop sleeping 1 ms runs at 240 Hz at best.
  - TCP retransmission timers and simulated loopback delay are rounded the same way [I].
- **Options:**
  - (a) Waits under a threshold go through the clamp-free path, and the restarted call re-checks its deadline. This is h0 in the yield runs. It is accurate but spins through messages until the deadline.
  - (b) Break the nesting chain: when a timer fires, resume through the message path, so the next setTimeout starts at nesting level 0. This keeps idle time idle [I].
  - (c) Hybrid: setTimeout for most of the wait, then (a) for the last few ms.
  - (d) scheduler.postTask with a delay. Whether it avoids the clamp is untested.

### 3. sched_yield does nothing [M]

- **Measured:** 33 ns in Chromium, 32 ns in Node, the same as any other cheap call (syscall.c:279 returns 0).
- **Effects:** a program spinning on sched_yield while it waits for another process gets nothing until the slice check. libc's regex.c:557 uses it as a yield point.
- **Options:**
  - (a) Yield only when the slice is over. This is sy in the yield runs; it matched no-yield speed in Node.
  - (b) Always one event-loop turn (block_raw(0)).
  - (c) Leave it and document it.

### 4. Only programs from the image are compiled once [M]

- **Where [V]:** proc.c:136 and fork.c:127 pass the module cache only for files the image owns. host.mjs:386 keys the cache on pointer and length.
- **Covered by this:** programs built by the in-OS cc, installed by apt, or kept in the store or an arena are compiled again on every start, and start on the slower baseline tier.
- **Measured:** /bin/true started 200 times, from the image versus the same file copied to /tmp (median of 3).

  | Where | Node | Chromium |
  |---|---|---|
  | From the image | 390 us | 385 us |
  | From /tmp | 412 us | 690 us |

  Larger programs cost more: PERFORMANCE section 4 has 1.4 ms to compile sh. The gap matters most for the package manager's and the compiler's output, which is the ecosystem the owners want.
- **Options:**
  - (a) Key the cache on inode plus a write generation the kernel passes, with an LRU because modules hold code memory.
  - (b) Key it on a content hash the kernel computes (SHA-256 is already in remote.c).
  - (c) Keep it as is and document it.

### 5. stdout is line-buffered even into pipes and files [M]

- **Where [V]:** libc/src/stdio.c:20 sets line buffering with no isatty check. stdio.c:45 flushes at every newline. About ten tools work around it with their own setvbuf; seq, awk and others do not.
- **Measured:** `seq 100000`, 589 KB of output.

  | Into | Node | Chromium |
  |---|---|---|
  | A pipe read in 64 KiB blocks | 34.5 ms | 29.4 ms |
  | /dev/null | 12.7 ms | 13.6 ms |

  Each line is one write call plus a reader wake.
- **Options:**
  - (a) Check isatty once at the first write; buffer fully when stdout is not a terminal.
  - (b) Let setvbuf set the size; it ignores the caller's buffer today (stdio.c:134).
  - (c) Larger buffers for files and pipes.
- **Note:** fewer, larger writes stretch finding 1 in time, so the two go together.

### 6. Pixels are copied six or seven times; the framebuffer lives in kernel memory that never shrinks [V, cost I]

- **Path:**
  1. The client draws into its window buffer.
  2. A partial-width present gathers rows into a temporary buffer (ui.c:234).
  3. sendto copies them into the socket ring (512 KiB).
  4. wm reads them into a 64 KiB buffer.
  5. wm copies them into its window copy.
  6. wm composes into its strip.
  7. The strip is written to /dev/fb0 (fb.c:51).
  8. The page shows it with putImageData.
- **Overhead:** every present takes two sendto calls. A full 1280x720 window fills the ring about seven times, with two parks each.
- **Memory:** fb_resize frees and reallocates w*h*4 in the kernel heap (fb.c:94). At 2560x1440 that is 14.7 MB of high-water mark that never goes back.
- **Tearing risk [I]:** the page samples kernel memory at any task boundary. The wm can be preempted between two band writes, so a frame can show half a composite.
- **Options:**
  - (a) The framebuffer in its own WebAssembly.Memory, like an arena: dropped on resize, viewed directly by the page.
  - (b) Header and rows in one writev or sendmsg. The kernel has both. This removes one copy and one call.
  - (c) A kernel present call that copies between process memories through the shims, skipping the ring.
  - (d) A present or commit call so the page sees only whole frames.
  - (e) A list of damage rectangles instead of one box.
- **Already measured:** removing the wm's window copies was 2.3 to 3.8 times slower (memory study).

### 7. Terminal output goes through a byte loop [V; flood measured earlier]

- **Where:** tty.c:156-173 copies user data to a 512-byte buffer, then calls out_char per byte into the ring, then copies ring to user. It writes at most out_room/2 per call. pts_read is also a byte loop.
- **Known figure:** the flood runs at 59 to 65 MB/s (PERFORMANCE section 5).
- **Options:**
  - (a) With OPOST/ONLCR off, a two-segment copy as pipe.c does.
  - (b) With ONLCR on, find newlines with memchr and copy the runs between them.
  - (c) Count newlines first, so the halving goes away.

### 8. Large external data passes through a whole-file kernel buffer [V]

- **Where:** remote.c:160 and :253 (kmalloc(size), imports up to 256 MiB) and store.c:494 (lazy store fetch). The data moves to an arena only afterwards.
- **Effect:** kernel memory never shrinks, so one 200 MB drop leaves the kernel at 200 MB or more, which defeats #73 for exactly those files. The store fetch makes three copies (store.mjs:215, 465).
- **Options:**
  - (a) A fixed bounce chunk (for example 256 KiB) drained into arena chunks, with hashing per chunk.
  - (b) The host writes straight into the arena memory it already holds, at offsets the kernel hands out.
  - (c) Stream store blocks instead of using getAll.
- **Measure next:** KernelMemory in /proc/meminfo before and after importing 100 MB, then after rm.

### 9. Other memory that never shrinks [V]

- **Image:** file data lives as slices of the tar (11.48 MB, per the options study).
- **Pipes:** every pipe takes 64 KiB up front (pipe.c:59). Sockets instead start at 4 KiB and double.
- **Spawn:** each spawn takes 64 KiB of scratch (syscall.c:150).
- **Programs in arenas:** copied whole into the kernel heap to start (proc.c:105).
- **Options:**
  - Lazy image data: the store's S_LAZY path, or the Blob and range options of the memory study.
  - Pipes that grow on demand.
  - The host compiles a program straight from its arena.

### 10. Allocators [M for libc, V for the kernel]

- **Design:** libc malloc and the kernel kmalloc are both first-fit address-ordered free lists. free walks the list to insert, and there are no size classes.
- **libc details (malloc.c):**
  - realloc always copies.
  - calloc zeroes pages fresh from memory.grow, which are already zero.
  - The first grow adds a page even when the space after __heap_base would do.
- **Measured:** random sizes 16 to 1,039 bytes over 256 slots cost 231 to 314 ns per free+malloc pair (glibc does this in tens of ns; PERFORMANCE section 3 has 55x on churn).
- **Options:**
  - Size classes for small blocks.
  - Boundary tags so neighbours merge in O(1).
  - Grow in place.
  - Skip zeroing fresh memory.
  - Kernel slabs for file, dentry and inode objects.

### 11. Clock reads and small host calls on hot paths [V; clock step M]

- **Clock reads:** each JavaScript clock read costs 59 to 120 ns (PERFORMANCE). One is made on every regular-file write (vfs.c:861, for mtime), on every ppoll even with no timeout (syscall.c:124), and per input event.
- **Clock step [M]:** 100 us in Chromium (no cross-origin isolation) and 0.1 us in Node. This affects CPU accounting and short sleeps.
- **Random bytes:** /dev/urandom and getrandom make one JavaScript call per 4 bytes (host.mjs:256).
- **Block cycles:** each block makes six JS-to-wasm calls. set_current is dead code by the architecture document's own account.
- **Options:**
  - A coarse kernel time, refreshed where the host already calls in.
  - Read the clock in ppoll only when a timeout is given.
  - A random_fill(ptr, n) import.
  - Merged block_enter and block_leave exports.
  - Serve COOP/COEP for 5 us clock resolution.

### 12. Wakeups left behind by poll [V, cost I]

- **Where:** ppoll adds the process to every fd's wait queue, and nothing removes it. Later events on those fds wake it for nothing. Each such wake costs a JSPI resume, a re-run of ppoll and a park.
- **Measured round trip:** a two-process pipe round trip, each read blocking, costs 3.8 us in Node and 9.2 us in Chromium [M]. The spurious-wake share is not measured.
- **Options:**
  - A per-process wake generation.
  - Record which queues a process joined and clear them on resume.

## Build and image [M unless marked]

- **Toolchain:** clang 23.1.5, every target at -O2.
- **WASM features in use:** clang's generic default: bulk memory, sign-ext, nontrapping-fptoint, reference types, multivalue, mutable globals.
- **Not in use:**
  - simd128: 0 v128 instructions in the kernel and 137 programs.
  - tail calls: lx only, 220 return_call.
  - exception handling: forktest only.
  - LTO.
- **Sizes and section shares:**

  | Part | Raw | gzip -9 | Notes |
  |---|---|---|---|
  | kernel.wasm | 163,489 | 66,263 | |
  | 137 programs | 5,701,976 | 1,873,130 as one stream | |
  | Custom sections (names, producers, target_features) | 148,438 | about 80,000 | 2.5% of the programs |
  | Fonts | 5,759,256 | | The two JetBrains Mono Nerd files are 2.86 MB gzipped, 54% of the 5,286,536-byte initrd.tar.gz |
  | Test, bench and demo programs in the image | 929,673 | about 338,000 | 18 modules |

- **-ffreestanding [V]:** it turns off compiler built-ins, so memcpy(&x, p, 4) and strlen("abc") stay real calls. Adding -fbuiltin after it did not bring them back (tested by the libc pass).
- **Stale document:** PERFORMANCE section 7's size table is out of date: kernel 39,084 and programs 1,775,489 then, against 163,489 and 5,701,976 now.
- **Options:**
  - (a) Strip custom sections from programs (--strip-all). Saves 148 KB raw and about 80 KB gzipped, at the price of names in browser stack traces. Kernel included or not.
  - (b) Fonts and test programs out of the default image. This is the largest lever, and it is #78's and the owner's call.
  - (c) Map string.h's memcpy, memset and memmove to __builtin_*, or build programs without -ffreestanding but with -nostdlib.
  - (d) simd128 per file in hot spots: libgfx blending and fill, libarc CRC and inflate, strlen and memchr. Every browser at the floor already supports it. Turning it on globally measured nothing earlier.
  - (e) Re-measure -Os on today's tree; the old study had programs 20 to 26% smaller with mixed speed.
  - (f) A smaller program stack. It is 1 MiB today, which is most of a small program's 17 initial pages and the clone copy cost.

## String functions [M]

strlen and memchr are byte loops (lib/string.c:6-43).

| Function, over 4 KiB | Node | Chromium |
|---|---|---|
| strlen | 3.1 us | 3.8 us |
| memchr | 2.5 us | 2.8 us |

That is 1.3 to 1.5 bytes per ns. memchr runs on every line-buffered fwrite.

- **Options:**
  - SWAR with aligned 8-byte loads, which cannot cross the end of memory.
  - i8x16 with simd128 for libc only.
  - Both matter only for long strings.

## System call design, before the colleague's PR [V]

- **32-bit arguments:** every argument and the return value are i32. lseek caps at 0x7fffffff (syscall.c:36), and file sizes are u32. The files branch keeps that (fadvise64 takes a long offset). WASM passes i64 natively.
  - (a) Keep i32 and document the 2 GiB limit.
  - (b) Widen the trampoline to i64 arguments and return value. This means a rebuild of every program; the argument-count change measured nothing.
  - (c) i64 variants only for the calls with offsets.
- **Dispatch depth:** a hot switch, then syscall_slow, then fs_syscall. The branches add a fourth level per subsystem (fio_syscall, time_syscall, lnx_syscall, sys_res_call). Probably a few ns [I].
- **struct stat:** the project's own layout (abi.h:172), not asm-generic's. Fine while lx translates it.
- **-ERESTARTSYS:** shares the return channel with results, which is fine because 512 is never a real errno. Every blocking call restarts from the start, so new calls have to stay correct on retry and cheap to redo.
- **sched_yield:** still a no-op on the time and processes branches.
- **Merge hazard [V]:** on origin/feat/syscalls-files, kernel/fileio.c reg_send reads `i->data + *pos` directly. The branch predates #73 (large files in arenas), so it is correct there. Once rebased on main it would read an arena file's chunk table as data for files over 256 KiB. The review should check every new call that touches i->data for IS_ARENA.

## User space, second tier [V, cost I unless marked]

- **Long work without calls:** sort, diff, sha256sum, gzip and tar do long work with few or no calls. With finding 1 they hold the tab far beyond 8 ms. No program yields by time except sh (check_intr) and lx.
- **vi:** re-highlights from line 0 on every render of a C file (vi.c:560). That is tens of ms per keystroke at the end of a 20k-line file.
- **sh:** reads one byte per call for scripts, the read builtin and the line editor. It matters only for `while read` over large files.
- **Polling:**
  - vi and htop reopen the theme file every second.
  - libclip waits for clipd in 5 ms sleeps, which really take 4 ms in Chromium (finding 2).
- **Glyph cache misses:** 4 or more heap round trips each through the slow allocator (ttf.c:317).
- **No SIMD in pixel loops:** gfx.c hspan_fill, hspan_blend, blit_alpha and glyph. -msimd128 does auto-vectorize hspan_fill (checked by the libc pass).

## lx, the compatibility path [V; figures from docs/LINUX-BINARIES.md]

- **Design:** an interpreter with a block cache.
  - Blocks of up to 64 instructions are decoded into 16-byte ops, kept in a 64K-entry hash, and chained.
  - Dispatch is a br_table.
  - Every guest register is a load and store on a global array, so V8 cannot keep registers in locals.
  - Returns go through a one-entry slot.
- **Speed:** 250 to 380 M guest instructions/s integer and 45 M floating point under Node. Chromium is 2.5 to 3.5 times slower, unexplained.
- **Process cost:**
  - Guest fork is emulated: it scans 262,144 pages of the 1 GiB window and copies every non-zero writable page.
  - Each exec starts with an empty code cache.
  - lx is built without pclone, and pclone would copy the whole 1 GiB window anyway.
- **Fit:** good as a layer. A host primitive that compiles runtime-made WASM (hot traces, registers in locals) would be a WASM-native capability that cc could use too. It would not pull the kernel toward Linux.
- **Options:**
  - (a) Runtime translation of hot blocks to WASM, batched per module.
  - (b) Translation ahead of time at install.
  - (c) Smaller steps: fused pairs, a return-address cache.
  - (d) Explain the Chromium gap first (bounds checks on the window [I]).

## Not measured yet (each has a concrete next step)

- Tearing under load, with present-check.mjs and an animation plus a busy process.
- KernelMemory after a 100 MB import.
- The terminal flood with the byte loop replaced.
- The share of spurious wakes.
- lx block profile.
- vi at the end of a large file.
- -Os, strip and simd128 rebuilds A/B.

None of these was run in this pass.
