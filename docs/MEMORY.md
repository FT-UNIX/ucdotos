# Memory: how UC.OS can give memory back to the browser

Stream `mem` (research and prototypes), started 2026-11-26. This is the stream's own
document; nothing in it is decided. It lays out options with the measurements behind
them. The owners choose. Where a measurement is still pending (the laptop was too busy for
timing), it says so. Every measurement was taken on the development laptop (Intel
i5-8250U, 8 threads, shared with other work), under Node 26.13 (V8 14.6) and headless
Chromium 158, on 2026-11-26. "Read" means taken from a document or source code, not tried
here. Firefox and Safari could not be run on this machine: everything said about them is
read, not measured.

Contents: 0 summary table, 1 the two numbers (size and live), 2 the platform (A),
3 moving a process: pre-copy migration (B), 4 file contents out of the kernel's memory (C),
5 process memory (D), 6 when to reclaim: policies (E), 7 the kernel itself (F),
8 open decisions, 9 how to reproduce, 10 sources.

## 0. Summary

| Option | Fixes | Cost when nothing is reclaimed | Measured benefit | Risk | Stands alone? |
|---|---|---|---|---|---|
| **Migration as built** (fork stream, `SYS_pmigrate`) | a process's freed heap | none (nothing runs until a move) | returns every free block of 64 KiB or more; pause 2.0 ms (96 KiB live), 10.1 ms (16 MiB), 36.2 ms (64 MiB), 81.0 ms (128 MiB), Node | pause grows with live size; the old memory stays until a garbage collection | yes |
| **Pre-copy migration** (section 3) | the pause of a large move | none until a move is planned; then the new memory is filled in slices, about 0.7 ms of work per MiB of live data | final pause 7 to 8 times shorter: 16 MiB 1.3 ms instead of 10.1; 64 MiB 5.0 instead of 36.2; 128 MiB 10.6 to 14.7 instead of 81.0; 512 MiB 55 instead of about 420 (Node; Chromium the same up to 128 MiB) | two memories alive for the length of the pre-copy; counts against the 125-memory limit meanwhile | needs migration |
| **GC nudge** (section 2.5) | dropped memories that wait seconds to minutes for a collection | none | creating one untouched 256 MiB memory makes V8 collect within 100 to 250 ms (Chromium and Node); 0.1 to 1.5 ms to create, no RAM | relies on a V8 heuristic, not on any specification; not measured in Firefox or Safari | yes; makes every other option return memory sooner |
| **Kernel reached through a table slot** (section 7) | makes the kernel movable at all | none measurable: getppid 14.3 ns best in Chromium both ways, 10.2 against 10.5 ns in Node | (enables moving the kernel) | small; the move itself is not built | prerequisite for moving the kernel |
| **File data in a few separate "segment" memories** (4.2, option 1) | kernel memory held by files | same copy as today (a cross-memory `memory.copy` costs the same as a local one) | segments can be emptied and dropped | uses some of the 125 memories; needs compaction | yes |
| **File data in WebAssembly GC arrays** (4.2, option 2) | kernel memory held by files, file by file | none for other calls; file reads and writes go through a copy loop | the engine frees each file's arrays itself (Chromium: after about 6.5 s idle) | copy is 2.4 to 4 times slower than `memory.copy` for 4 KiB and above (no bulk copy exists between GC arrays and linear memory) | yes |
| **Bounded page cache over browser storage** (4.2, option 3) | bounds kernel memory by construction | none on a cache hit; a miss parks the caller | (not built; design over the vfs stream's store) | a miss costs an IndexedDB read, about 1 ms or more | needs persistence |
| **File data in JavaScript ArrayBuffers** (4.2, option 4) | kernel memory held by files | JavaScript on the data path | memory freed per buffer by the collector | 77 to 150 ns per call more than `memory.copy` for small reads, about 84 ns at 4 KiB; the same at 1 MiB | ruled out for small I/O by the numbers |
| **Allocator changes** (3.4) | how much a move must copy, how often one is needed | none if done right; to be measured | not built | changes every program's malloc | yes |
| **Reclaim policies** (section 6) | when to move whom, automatically | bookkeeping off the hot path (sampling every 100 ms or more) | simulated on traces: see 6.4 | wrong parameters move programs back and forth | needs migration |

What the measurements rule out:
- **Getting more than about 125 memories in Chromium** by anything a page declares
  (maximum size, shared, memory64): section 2.2. The limit is the address space V8
  reserves per memory inside its 1 TiB sandbox, 8 GiB per 32-bit memory.
- **Releasing pages inside a memory**: no engine that ships has it (`memory.discard` is a
  phase 1 proposal; V8's flag for it enables nothing in V8 14.6). Section 2.3.
- **JavaScript ArrayBuffers for file data used with small reads and writes**: a call through
  JavaScript adds about 80 to 150 ns per call (measured 64 B and 4 KiB, Node and Chromium).
- **Byte-by-byte copy loops over GC arrays**: 4.2 to 5 microseconds for 4 KiB, against
  0.06 to 0.07 for `memory.copy`. Only 128-bit loops are worth considering.

## 1. Two numbers: size and live

Every process has two numbers, and only their difference can be given back.

- **Size**: how big its WebAssembly memory is. A program's `malloc` makes it bigger with
  `memory.grow` when it runs out of room. Nothing can make it smaller. `free()` does not
  change it.
- **Live**: the part of that memory the program is really using right now. `malloc` makes
  it go up, `free` makes it go down. Live = size minus the free blocks inside the heap.

The browser only pays real RAM for pages that were written at least once (measured:
untouched pages cost nothing, in Node and in Chromium). So what a process really costs is
"every page it ever wrote", which is between live and size.

A reclaim (a "move", section 3) copies the live part into a fresh memory and drops the old
one. It returns the gap between what the process had written and what it still uses.
Nothing more. Two cases follow from that:

- A program whose live bytes went up and came back down (a terminal that cleared its
  scrollback, an editor that closed a big file, a package manager that finished reading an
  index) has a gap. A move returns it.
- A program whose live bytes keep climbing has no gap: everything it holds, it uses. That
  is growth, or a leak. No reclaim helps. What the system could do about it is a separate
  question (section 6.6).

The trace tools of this stream show both numbers per process (`tools/mem-proto/tracesum.mjs`).
Today the kernel only knows the size (it can ask the copy shim for the page count). Live
is known only inside the process, by its allocator. Making it visible in `procinfo` and
`htop` needs one of: (a) the libc reports its counters to the kernel now and then (a new
private call, or a field the kernel reads; costs a call per report, not per malloc); (b)
the kernel reads the allocator's counters out of the process memory through the copy shim
when asked (needs a fixed, known address for them, for example a pointer passed once at
start); (c) the host calls an export such as the `__mem_stats` of this stream's trace
build. (b) and (c) cost nothing until someone looks.

Measured (traces, section 6.3): the window manager is 15.0 MiB in size with 3.6 MiB free
while windows open and close; a terminal after filling its 5,000 lines of scrollback and
`clear` is 18.9 MiB with 10.9 MiB free; vi holding a 4.8 MiB file of 700,000 lines is 56.6
MiB with 48.5 MiB live; the shell is 1.4 MiB with nothing to reclaim.

## 2. The platform (A)

### 2.1 How engines back a wasm memory

A 32-bit wasm memory can address 4 GiB. To avoid checking every load and store against
the memory's size, engines on 64-bit machines reserve address space (not RAM) for the
whole 4 GiB plus guard regions, and let the processor's page protection catch accesses
past the end (a "trap handler" turns the fault into a wasm trap). RAM is committed by the
operating system page by page when a page is first written.

- **V8 (Chromium, Node)**, read in `src/objects/backing-store.cc`: with the trap handler,
  a 32-bit memory reserves `kFullGuardSize32 = 8 GB`, whatever its declared maximum. A
  64-bit memory (memory64) reserves `kMaxMemory64Size`, with trap handling on by default
  (`--wasm-memory64-trap-handling`). Without the trap handler, the reservation is the
  memory's capacity. When a reservation fails, V8 collects garbage and retries.
  Measured here (Node, address space growth for 100 memories): **8.000 GiB per 32-bit
  memory**, with no maximum and with a maximum of one page; **16.000 GiB per memory64**.
- **SpiderMonkey (Firefox)**, read in `js/src/wasm/WasmMemory.cpp` and
  `js/src/vm/ArrayBufferObject.cpp`: "huge memory" reserves 4 GiB plus a guard for every
  32-bit memory on x64, arm64 and riscv64; memory64 always uses explicit bounds checks.
  The total reserved is tracked: garbage collection starts at 100 huge memories, full
  collections near the limit, and allocation fails at 1,000 huge memories (75 on Android
  arm64).
- **JavaScriptCore (Safari)**, read in `Source/JavaScriptCore/runtime/BufferMemoryHandle.cpp`
  and `OptionsList.h`: "fast memory" reserves 4 GiB plus a 128-page red zone, at most
  `maxNumWasmFastMemories` = 8 (3 without the large Gigacage); past that the allocator
  asks the caller to reclaim (`SyncTryToReclaimMemory`). What the caller does next (fall
  back to bounds-checked memory, or fail) was not found in the parts read.

### 2.2 Why Chromium stops at about 125 memories

Verified by experiment and reading. Chromium enables the V8 sandbox: every ArrayBuffer
and wasm memory must live inside one reserved region, 1 TiB on desktop
(`include/v8-internal.h`: `kSandboxSizeLog2 = 40`). 1 TiB divided by 8 GiB is 128. Part of
the sandbox holds other things, which leaves 125.

| Memory declared as (Chromium 158, `tools/mem-proto/chrome.mjs count`) | Live memories before "could not allocate memory" |
|---|---|
| 32-bit, no maximum | 125 |
| 32-bit, maximum 1 page | 125 |
| 32-bit, maximum 65536 pages (4 GiB) | 125 |
| shared, maximum 1 page | 125 |
| shared, maximum 16384 pages | 125 |
| memory64, maximum 1 page, maximum 16384 pages, no maximum | 61 to 62 (16 GiB each) |
| 32-bit, maximum 1 page, Chromium started with `--disable-features=WebAssemblyTrapHandler` | 3,000 (the test's cap) |
| 32-bit, any, with V8 `--wasm-enforce-bounds-checks` | 124 to 125 (the reservation does not change) |

Node is built without the sandbox (`process.config.variables.v8_enable_sandbox` is 0), so
its limit is the 128 TiB of user address space: 128 TiB / 8 GiB = 16,384, the 16,360 the
fork engineer measured.

The real rule: **in Chromium on 64-bit desktop, every live 32-bit memory costs 8 GiB of a
1 TiB budget, and nothing a page can declare changes that.** Only the user (a browser
flag) or Google (a smaller guard, a bigger sandbox) can. Read, not measured: V8 sets the
sandbox to 128 GB on Android, arm64 ChromeOS and RISC-V, and 16 GB on iOS. With the same
8 GiB per memory that would allow about 15 memories on Android Chrome, and the trap handler
question there was not checked. This is the most important unknown for running UC.OS on
phones.

What it means: processes, dropped-but-not-yet-collected memories (after exit, exec,
migrate) and any file "segments" all share these 125. A pre-copy migration holds two for
a while.

### 2.3 Can pages inside a memory be released?

- `memory.discard` (zero a range and let the OS take the pages back) is part of the
  memory-control proposal, which is at **phase 1** (WebAssembly proposals list, read
  2026-11-26). Firefox had a prototype behind a preference (Mozilla bug 1804310).
- V8 has a flag `--experimental-wasm-memory-control`. Tested in Node 26 (V8 14.6) and
  Chromium 158 with the flag: no `Memory.prototype.discard`, and the instruction (encoded
  as in the Firefox prototype, `0xfc 0x12`) does not validate. The flag enables nothing
  observable.
- Resizable buffers (`memory.toResizableBuffer()`, present in both): growing works,
  shrinking is refused ("Invalid length parameter").
- Custom page sizes (phase 3) would let a memory have tiny pages and a tiny maximum. It
  does not release anything, but an engine could then skip the 8 GiB reservation for small
  memories. Not shipped; whether engines would do that is not known.

So today the only way to give back part of a memory is to stop using that memory and make
a new one: migration.

### 2.4 When is a dropped memory really freed?

Re-measured (Chromium 158, PSS summed over every Chromium process; Node, RSS):

| After dropping a written 256 MiB memory | Released? |
|---|---|
| 10 s idle (Chromium and Node) | no |
| 10 s with 20 MB/s of short-lived JavaScript objects (Chromium) | no |
| 10 s of making and dropping 1 MiB GC arrays (Chromium) | no |
| making and writing a 16 MiB memory every 500 ms (Chromium) | yes, after about 5 s (about 160 MiB of new memories) |
| a forced collection (DevTools `HeapProfiler.collectGarbage`, Node `gc()`) | at once (5 to 35 ms) |

Repeated create, write and drop of 64 MiB memories every 200 ms climbed to 702 MiB (11
dead memories) before V8 collected by itself.

A trap found on the way: **a suspended `async` JavaScript function keeps the values of
its old local variables alive.** A memory created inside an async function that later
awaits was not freed even by a forced collection; created in a separate ordinary function,
it was. The host's code must never hold an old instance or memory in a local of an async
function that stays suspended. (The current host does not appear to; worth a check when
changing it.)

### 2.5 The GC nudge

Measured, Chromium 158 and Node 26: creating one **untouched** wasm memory of 256 MiB or
more, and dropping it at once, makes V8 run a collection within 100 to 250 ms, which frees
the dead memories. 64 MiB is not enough (not freed within 1.5 s). Creating it takes 0.1 to
1.5 ms and costs no RAM (the pages are never written). The longest gap in the event loop
during the next 1.5 s was 18 to 28 ms, against 7 to 12 ms without a nudge (the measurement
itself causes some of that).

Why it works (inferred, not read in V8's code): V8 counts wasm memories as "external
memory" by their size, and a large jump in external memory starts a collection. The pages
do not have to be written for that.

It is a workaround: it relies on how V8 decides to collect, which can change, and was not
tried in Firefox or Safari (Firefox triggers collections by the count of reserved
memories, section 2.1, so a different nudge may be needed there). It costs one of the 125
memory slots for an instant.

### 2.6 Can a page get a reclaimed memory back, or reuse one?

The owner asked whether pages, once reclaimed, can be handed out again. In wasm terms:

- A memory's "pages" (64 KiB) are only a unit of its size. A memory can grow by more pages,
  never give any back. There is no instruction or API that returns pages, and none that
  hands a page from one memory to another.
- A whole dropped memory, once collected, gives everything back: its RAM and its 8 GiB of
  reserved address space. Measured: after 125 memories were dropped and a collection ran,
  125 new ones could be made again (`count` experiment, `againAfterGc`). Before the
  collection, the slot is still taken.
- A memory can be reused, but not cleaned: a program can be linked to import its memory
  (`--import-memory`) instead of defining it, and the host could then hand a used memory to
  a new process (after zeroing it). That saves the page faults (the pages are already
  committed, which section 3 shows is most of a copy's cost) and saves a slot, but not RAM:
  the zeroed pages stay committed. It is a speed tool (for spawn, fork, or as the target of
  a move), not a reclaim tool. Not built; the sizes must also fit (a memory can only grow).

### 2.7 Other signals a page might use

- `performance.measureUserAgentSpecificMemory()` exists only on cross-origin-isolated
  pages; it was `undefined` here. It reports memory, it does not free any.
- `navigator.deviceMemory`: 32 in headless Chromium here (the specification rounds and caps
  it; ordinary Chrome reports at most 8). Usable as a rough budget, nothing more.
- No page-visible memory pressure event exists in Chromium.

## 3. Moving a process: pre-copy migration (B)

### 3.1 What makes today's pause long

The fork stream measured the pause of `SYS_pmigrate` at 2.0 ms (96 KiB live), 5.8 ms (16
MiB), 60 ms (64 MiB), 138 ms (128 MiB) on a heavily loaded machine, and found that copying
into a fresh memory is about 8 times slower than into one written before. Re-measured in the
OS here (`clonetest migrate`, Node, load 3.2): **10.1 ms with 16 MiB live, 36.2 ms with 64
MiB, 81.0 ms with 128 MiB.** In isolation (`exp.mjs precopy`, Node, load 3.0), the copy alone
into a fresh memory: 10.7 to 17.2 ms (16 MiB), 42 to 49 ms (64 MiB), 88 to 102 ms (128 MiB),
416 ms (512 MiB). Into a memory whose pages were written before: 1.3 to 1.5, 5.0 to 6.3, 10.6
to 14.7 and 54.7 ms. The difference, about 8 times, is the operating system handing out
fresh pages one fault at a time.

### 3.2 The idea, adapted to what wasm allows

The owner's idea: spread a big reclaim over many small steps. A process cannot be copied
piece by piece while it runs (wasm has no write barrier or dirty-page tracking, so the
copy would be wrong where the program changed memory after its piece was copied). What can
be spread out is the expensive part, the page faults:

1. Decide that process P will be moved (policy, section 6).
2. Make the new memory now (same size). In small slices, spread over time, write its pages
   (pre-fault), and copy P's live ranges into it (pre-copy). P keeps running in its old
   memory.
3. At P's next system call, stop it, copy its live ranges once more into the now-warm
   memory, and switch (same as `SYS_pmigrate` today).

Final pass, measured (1% of the pages changed after the pre-copy, best of 3 runs, load
about 3): a plain full re-copy takes 1.3 ms (16 MiB), 5.0 ms (64), 10.6 ms (128), 54.7 ms
(512); comparing page by page (128-bit) and copying only the changed pages takes 2.1, 9.0,
16.5 and 114 ms; the compare alone with nothing changed 1.9, 7.9, 16.8 and 81 ms. **A plain
re-copy is faster than comparing**, because `memory.copy` streams at memory speed and a
compare has to read both copies. So the final pass is a plain copy, at about 0.1 ms per MiB
of live data.

Slices: pre-faulting 1 MiB takes 0.55 to 0.64 ms (Node and Chromium alike); pre-copying 1
MiB into pre-faulted memory 0.10 to 0.14 ms. A 2 ms slice therefore prepares about 3 MiB.

| Live | Pause today, in the OS (Node) | Copy into a fresh memory (Node / Chromium) | Final pause after pre-copy, copy only (Node / Chromium) | Pre-copy work in slices (Node) | 2 ms slices needed |
|---|---|---|---|---|---|
| 16 MiB | 10.1 ms | 10.7 to 17.2 / 12.2 to 16 ms | 1.3 to 1.5 / 1.4 to 1.8 ms | 12.5 ms | about 6 |
| 64 MiB | 36.2 ms | 42 to 49 / 41.5 to 45.9 ms | 5.0 to 6.3 / 5.2 to 6.2 ms | 49 ms | about 25 |
| 128 MiB | 81.0 ms | 88 to 102 / 86.6 ms (one outlier 426) | 10.6 to 14.7 / 10.6 to 15 ms | 99 ms | about 50 |
| 512 MiB | not run | 416 ms / not run | 54.7 ms / not run | 484 ms | about 240 |

What this answers in the owner's idea: the expensive part (faults) can indeed be spread as
2 ms slices, for example one every few seconds. What cannot be spread is the final pass:
without dirty-page tracking, the process must be stopped once while everything live is
copied again, at about 0.1 ms per MiB. So a 16 MiB process stops for about 1.5 ms instead
of 10, a 128 MiB process for 11 to 15 ms instead of 81, a 512 MiB one for about 55 ms
instead of 420. Pre-copy cuts the pause by 7 to 8 times; it does not make a large move
invisible. (A process could split its own final pass only if it knew which pages it
changed, which C programs cannot tell.)

Costs: the pre-copy's copying is wasted work (the final pass copies everything again);
the new memory's pages are paid for during the pre-copy (peak = old size + live, as today,
but for longer); and the two memories hold two of the 125 slots meanwhile.

### 3.3 Who runs the slices, and what a slice delays

There is one thread. A slice is work the host does between two tasks of the event loop (a
`MessageChannel` message or a timer, as the host already uses for yields). While it runs,
nothing else runs: no process, no frame, no input. A 2 ms slice every few seconds costs
about 0.1% of the time and delays at most one frame by 2 ms. The host would have to:

- keep a "planned move" per process: the new memory and how far the pre-copy got;
- run slices only when the event loop is idle (no process ready to run), so the slice
  takes time nobody wanted;
- re-plan when the process grows (memory.grow) during the pre-copy: the new memory must
  grow too.

Not built: the host part. What exists is the measurement in isolation. The kernel side
needs no change (a move is still `SYS_pmigrate`); the host needs a "prepare" step that the
policy calls ahead of the move, and `migrate` must use the prepared memory when present.

### 3.4 Copy less in the first place

- **The libc's allocator** is first fit over an address-ordered free list. It already
  reuses the lowest free block, which keeps the top of the heap free when the program
  frees in a stack-like way. It does not put big blocks anywhere special.
- `__migrate_ranges` skips free blocks of 64 KiB or more. A program whose live data is
  scattered between many small holes copies the holes too.
- Options (not built, to be measured): serve blocks of 64 KiB and more from the top of the
  heap downward, so that big temporary buffers never sit between long-lived small objects;
  separate size classes into regions so small long-lived objects stay together; a
  `calloc` of fresh memory at the top need not zero (fresh wasm pages are zero), which
  avoids touching pages that are never used.

## 4. File contents out of the kernel's memory (C)

### 4.1 Where kernel memory goes today

- At boot, the whole image (`initrd.tar`) is copied into kernel memory and stays there:
  file data is used in place. A 130 MiB image means 130 MiB of kernel memory for ever.
  (Read in `boot/host.mjs` and `kernel/vfs.c`. The page also holds the downloaded copy
  until the first collection after boot; read in `boot/page.mjs`, not measured.)
- A file that is written gets its own heap block, grown by doubling with `krealloc`
  (`reg_reserve` in `kernel/vfs.c`). The old block is freed but the heap does not shrink.
  Measured in the vi trace: writing one 4.8 MiB file with `seq` took kernel memory from
  11.75 to 31.0 MiB.
- Each window manager client has a socket with two 512 KiB buffers (`kernel/sock.c`):
  opening and closing six terminals took kernel memory from 11.75 to 20.75 MiB. (Buffers
  that were never written cost no RAM; the size figure overstates what is resident.)

The kernel addresses file data only through its own structures (`inode->data`), never
through pointers held by programs. So, unlike a C heap, file data can be moved.

### 4.2 Options

1. **Segments**: a few separate wasm memories that hold file extents. The kernel reads and
   writes them through a shim like the process copy shim (`memory.copy` between two
   foreign memories costs the same as a local copy: 18.4 ns for 64 B, 107 ns for 4 KiB, fork
   stream). A segment whose extents are all moved out (compaction) is dropped. Each segment
   is one of the 125 slots and up to 4 GiB. Compaction copies at `memory.copy` speed (1 MiB
   in about 32 us warm, about 0.6 ms into fresh pages, section 3). Cost when idle: none.
   Complexity: an extent allocator, a compaction pass, a second shim per segment.
2. **WebAssembly GC arrays**: each file's data as arrays (`array` of `i64` or `v128`)
   referenced from a table in a small hand-written module, as the trampoline and shim are
   today. The engine frees an array when nothing references it, file by file, with no
   limit on their number. The catch: **no instruction copies between a GC array and linear
   memory** in what engines ship (`array.copy` is array to array; `array.new_data` and
   `array.init_data` copy from data segments, not memory; the multibyte-array-access
   proposal, phase 2, adds wider loads from i8 arrays, not bulk copies). So the copy is a
   loop. Measured per call, best of 9 (Node) and 7 (Chromium) batches, load about 3.3,
Node first and Chromium in brackets:

   | Bytes | `memory.copy` (today) | 128-bit loop, unrolled 4x | 128-bit loop | 64-bit loop | byte loop | JS typed-array set (option 4) |
   |---|---|---|---|---|---|---|
   | 64 | 8.6 to 29 ns (28) | 6.0 (4.7 to 5.2) | 9.0 to 23 (5.9 to 7.0) | 25 to 28 (12.5) | 84 to 85 (57 to 61) | 88 to 176 (105 to 198) |
   | 4 KiB | 72 ns (60) | 193 to 268 (229 to 236) | 383 to 441 (325 to 506) | 723 to 805 (367 to 571) | 4,825 to 4,853 (4,178 to 4,976) | 156 (143) |
   | 1 MiB | 27.8 us (29.5) | 66.8 to 79.5 (74.1 to 79.2) | 98.7 to 111 (105 to 112) | 176 to 194 (138 to 190) | 1,262 to 1,268 (1,075 to 1,175) | 30.0 (29.2) |

   Where two numbers are given they are the two directions (into and out of the array). The
   64-byte `memory.copy` figure varied between runs (8.6 ns in an earlier run, 28 to 29 ns in
   this one; probably whether V8 had optimised that function yet, since it is measured first);
   the 4 KiB and 1 MiB rows were stable between runs.

   Reading the table: with the unrolled 128-bit loop, small reads cost about the same as
   today; 4 KiB costs 2.7 to 4 times more; 1 MiB 2.4 to 2.9 times more. A dropped array set was released by Chromium on its own
   after about 6.5 s idle, and at once on a forced collection (256 MiB in 1 MiB arrays).
   GC arrays ship in Chrome 119, Firefox 120, Safari 18.2 (release notes, from memory, not checked here), all below the project's
   JSPI floor, so they cost no browser support. Cost when idle: none. Complexity: a
   hand-assembled module of about the size of the experiment's (`copyModule` in
   `tools/mem-proto/exp.mjs`), and the kernel's file code calling it instead of `memcpy`.
3. **Bounded page cache over browser storage**: the vfs stream already stores file data
   as 64 KiB blocks (`B sid n` records in IndexedDB, `kernel/store.c` in their worktree)
   and loads a file's contents lazily on first open, parking the caller until
   `store_filled`. A cache with a fixed budget would sit on that: clean blocks (already
   stored) can be evicted at any time and fetched again on a miss with the same
   park-and-retry path (per block instead of per file); dirty blocks are written back
   before eviction (the store already drains dirty data in batches). The image's own files
   would have to be in the store too (or read from the image kept outside kernel memory),
   or they stay resident. This bounds kernel memory by construction. Cost on a hit: none.
   Cost of a miss: an IndexedDB read (their measurement: about 1.3 ms for a one-record
   transaction, 100 MiB as 64 KiB blocks read back in 1.8 s). Needs persistence; not
   built.
4. **JavaScript ArrayBuffers held by the host**: the kernel calls a host function that
   copies with a typed array. Measured: 88 to 176 ns per call in Node and 105 to 198 ns in
   Chromium for 64 bytes, against 9 to 29 ns for `memory.copy`; 156 against 72 ns (Node) and
   143 against 60 ns (Chromium) for 4 KiB; for 1 MiB the cost is the same as
   `memory.copy`. Puts JavaScript on the data path, which the design avoids everywhere
   else. Ruled out for small I/O; possible for whole-file loads.
5. **A separate memory for the image only**: the image is read-only. Kept in its own
   memory, read through a shim, it would still be resident (it must be written there once),
   so alone it returns nothing; it only stops the image from mixing with the kernel heap.
   Combined with option 3 (image files in the store) it is unnecessary.
6. **Kernel heap policy for growing files** (small change, not measured): grow file blocks
   in fixed steps or extents instead of doubling, so a growing file does not leave freed
   blocks of 1x, 2x, 4x... behind.

## 5. Process memory (D)

C programs hold raw pointers, so their heap can never be compacted. What can be done:

- **Migration** (section 3).
- **A second memory for big buffers**: plain C pointers address only memory 0. Reaching a
  second memory needs explicit instructions (`memory.copy` with another memory index, or
  loads with a memory index), which clang does not emit for ordinary C. A small library
  for the few programs that need it would look like: `bb = bigbuf_new(bytes)` (the host
  makes a memory), `bigbuf_read(bb, off, dst, n)`, `bigbuf_write(bb, off, src, n)`,
  `bigbuf_free(bb)` (drop it: freed at the next collection). Each one is one of the 125
  slots; a GC-array version (4.2, option 2) has no slot limit but copies 2.4 to 4 times slower.
- **Start small, grow in small steps**: the libc grows in steps of 4 pages (256 KiB) and the
  program stack is 1 MiB at the start of memory. Untouched pages cost nothing, so a smaller
  start saves nothing real; nothing to gain here.
- **An allocator that returns to a compact state more often** (section 3.4).
- **Process recycling**: a long-lived program re-runs itself (`execve` of itself) at an
  idle point, carrying its state in files or arguments. Returns everything; only programs
  written for it can do it.
- **A service manager** (the owners decided there will be one, reading a subset of systemd
  unit files): see 6.6.

## 6. When to reclaim, automatically (E)

### 6.1 What every policy needs at run time

All of these sample, they never hook `malloc` or a system call:

- size per process: the kernel can read it at any time (copy shim `s()`), or the host
  (`memory.buffer.byteLength`);
- live per process: needs the allocator's counters (section 1; the trace build reads them
  with `__mem_stats` every 100 ms; walking the free list cost was not measured, it is linear
  in the number of free blocks, 1 to 19 in the traces);
- whether the process is idle: the kernel knows (parked in a blocking call, CPU time from
  `proc_account`);
- the total: the sum of sizes, or of estimated resident memory.

Where it lives: in the kernel's existing every-256th-call slow path or a timer in the host,
at most every 100 ms. Never on the system call hot path.

### 6.2 The policies

- **Fixed thresholds**: move when the gap is at least X (8 MiB) and at least Y (25%) of
  resident, the process has been quiet 1 s, and at most once per T (10 s).
- **Growth-aware with hysteresis** (the owner's idea): track the peak of live over the last
  120 s; move only when live has stayed below (1 - h) of it (h = 0.4) for W. W is learned:
  when a process comes back up after a low phase, W becomes twice that phase, so a program
  that breathes in and out is moved at most once.
- **Cost against benefit**: move when MiB returned per millisecond of pause (pause model
  from section 3) is at least R (0.5).
- **Global pressure**: a total budget (here 96 MiB; in practice a share of
  `navigator.deviceMemory`); when over it, move the process with the best MiB per ms.
- **Combined** (the owner's preference): the budget decides when (or, under budget, only a
  gap over half of resident); cost against benefit decides which process; hysteresis and a
  lifetime rule decide who may not be moved. Parameters: budget 96 MiB, highFrac 0.5,
  minAge 15 s, quietGrow 10 s, h 0.4, W 5 s (learned upward), R 0.2, at most once per 30 s.
- **Lifetime rule** (inside Combined, also tested alone by switching it off): do not move a
  process younger than minAge or that grew by 1 MiB or more within the last quietGrow. A
  compiler or an install that is still allocating will exit and return everything anyway.

### 6.3 The traces

Recorded with the real programs (Node, `tools/mem-proto/trace.mjs`, samples every 100 ms):
`desktop` (six terminals opened and closed three times), `scroll` (a terminal fills its
scrollback twice, then clears), `vi` (a 4.8 MiB file), `shell` (loops and pipelines).
Synthetic, from the shapes of programs not in this tree: `pkg-install` (35 MiB peak while
reading the Debian index, exits at 25 s), `pkg-session` (the same, stays open),
`compiler` (grows to 60 MiB in 8 s, exits at 9 s), `breather` (10 MiB, 40 MiB for 5 s of
every 20 s), `leak` (+1 MiB every 5 s), `editor` (30 MiB for 20 s, then 1.5 MiB), and all
of them at once (`mixed`).

### 6.4 Results

`node tools/mem-proto/policy.mjs --traces=build-scratch/traces`. "Wasted" = the process
exited within 10 s of the move, or came back to 90% of its old resident within 30 s.
"Saved" = resident MiB times seconds, compared with never moving.

Pause model **cold**. Each cell: moves (wasted), MiB returned, longest pause, MiB*s saved. 0 = never moved.

| Trace | fixed | hysteresis | costbenefit | global | combined | combined-no-lifetime |
|---|---|---|---|---|---|---|
| desktop | 0 | 0 | 1 (0), 4.5, 5.3 ms, 85 | 0 | 0 | 0 |
| scroll | 2 (1), 21.1, 6 ms, 18 | 0 | 2 (1), 21.1, 6 ms, 42 | 0 | 0 | 0 |
| shell | 0 | 0 | 0 | 0 | 0 | 0 |
| vi | 0 | 0 | 0 | 0 | 0 | 0 |
| pkg-install | 0 | 1 (1), 29.6, 4.7 ms, 254 | 0 | 0 | 0 | 1 (0), 31, 4 ms, 387 |
| pkg-session | 1 (0), 29, 5 ms, 2410 | 1 (0), 29, 5 ms, 2149 | 1 (0), 29, 5 ms, 2410 | 0 | 1 (0), 29, 5 ms, 2178 | 1 (0), 29, 5 ms, 2294 |
| compiler | 0 | 0 | 0 | 0 | 0 | 0 |
| breather | 6 (6), 180, 7 ms, 2520 | 1 (1), 30, 7 ms, 150 | 6 (6), 180, 7 ms, 2520 | 0 | 1 (1), 30, 7 ms, 150 | 1 (1), 30, 7 ms, 300 |
| leak | 0 | 0 | 0 | 0 | 0 | 0 |
| editor | 1 (0), 28.5, 2.7 ms, 1969 | 1 (0), 28.5, 2.7 ms, 1713 | 1 (0), 28.5, 2.7 ms, 1969 | 0 | 1 (0), 28.5, 2.7 ms, 1855 | 1 (0), 28.5, 2.7 ms, 1855 |
| mixed (all at once) | 10 (7), 258.6, 7 ms, 6917 | 4 (2), 117.1, 7 ms, 4266 | 11 (7), 263.1, 7 ms, 7027 | 10 (4), 185.1, 27.8 ms, 6105 | 3 (1), 87.5, 7 ms, 4180 | 4 (1), 118.5, 7 ms, 4834 |

Pause model **warm**. Each cell: moves (wasted), MiB returned, longest pause, MiB*s saved. 0 = never moved.

| Trace | fixed | hysteresis | costbenefit | global | combined | combined-no-lifetime |
|---|---|---|---|---|---|---|
| desktop | 0 | 0 | 1 (0), 4.5, 0.7 ms, 85 | 0 | 0 | 0 |
| scroll | 2 (1), 21.1, 0.8 ms, 18 | 0 | 2 (1), 21.1, 0.8 ms, 42 | 0 | 0 | 0 |
| shell | 0 | 0 | 0 | 0 | 0 | 0 |
| vi | 0 | 0 | 1 (0), 8, 4 ms, 116 | 0 | 0 | 0 |
| pkg-install | 0 | 1 (1), 29.6, 0.6 ms, 254 | 0 | 0 | 0 | 1 (0), 31, 0.5 ms, 387 |
| pkg-session | 1 (0), 29, 0.7 ms, 2410 | 1 (0), 29, 0.7 ms, 2149 | 1 (0), 29, 0.7 ms, 2410 | 0 | 1 (0), 29, 0.7 ms, 2178 | 1 (0), 29, 0.7 ms, 2294 |
| compiler | 0 | 0 | 0 | 0 | 0 | 0 |
| breather | 6 (6), 180, 1 ms, 2520 | 1 (1), 30, 1 ms, 150 | 6 (6), 180, 1 ms, 2520 | 0 | 1 (1), 30, 1 ms, 150 | 1 (1), 30, 1 ms, 300 |
| leak | 0 | 0 | 0 | 0 | 0 | 0 |
| editor | 1 (0), 28.5, 0.3 ms, 1969 | 1 (0), 28.5, 0.3 ms, 1713 | 1 (0), 28.5, 0.3 ms, 1969 | 0 | 1 (0), 28.5, 0.3 ms, 1855 | 1 (0), 28.5, 0.3 ms, 1855 |
| mixed (all at once) | 10 (7), 258.6, 1 ms, 6917 | 4 (2), 117.1, 1 ms, 4266 | 12 (7), 271.1, 4 ms, 7143 | 10 (4), 185.1, 4 ms, 6105 | 3 (1), 87.5, 1 ms, 4180 | 4 (1), 118.5, 1 ms, 4834 |

### 6.5 What the simulation shows

Read these as a comparison of rules on the same inputs, not as predictions: the recorded
traces are 17 to 29 s long (a policy that waits 10 to 15 s has little room in them), the
synthetic ones are shapes. Pause models: "cold" is today's `SYS_pmigrate` measured in the
OS (10.1 ms for 16 MiB, 36.2 for 64, 81.0 for 128, 2.0 for 96 KiB), "warm" is the final
pass after pre-copy (section 3.2) plus 0.2 ms for the new instance.

- **Most of the time there is nothing to do.** The shell, the compiler run and the steady
  grower never offer a gap worth a move: every policy leaves them alone, which is correct.
  The desktop offers 3.6 to 4.7 MiB per process; only cost against benefit takes it.
- **Fixed thresholds and cost against benefit move a breathing program every cycle**: 6
  moves in 120 s on `breather`, all 6 wasted (it grew back each time). With the learned
  wait (hysteresis, combined) it is moved once, and that one move is wasted too (the rule
  learns from the first breath).
- **Global pressure alone waits until the budget is exceeded**, then picks the best ratio,
  which tends to be the biggest gap: it made the longest pause of any policy (27.8 ms with
  today's copy, 4.9 ms with pre-copy, on the `mixed` trace) and did nothing at all on any single trace that stays
  under 96 MiB.
- **Combined made the fewest moves and the fewest wasted ones** on `mixed`: 3 moves, 1
  wasted, longest pause 7 ms (today's copy), against 10 to 12 moves with 4 to 7 wasted for the single
  policies. It returned less (87.5 MiB against 117 to 271) and saved less memory over time
  (4,180 MiB*s against 4,266 to 7,143), because it waits longer before acting.
- **The lifetime rule** (minAge 15 s, quietGrow 10 s) removed one wasted move on `mixed`
  and cost 654 MiB*s of savings there. On `pkg-install` (a process that lives 25 s) it
  prevented a move that was in fact useful (31 MiB returned, 387 MiB*s saved, the process
  ran 14 s more). On `compiler` (exits at 9 s) nothing would have moved anyway, because it
  never stops growing until it exits: "still growing" already protects it. So from these
  traces, "active" (grew within the last few seconds) is what protects short jobs; "young"
  adds little and hurts processes that live 15 to 60 s. What "young" should mean cannot be
  settled with these traces; it needs traces of real installs and compiler runs from the
  pkg and cc streams.
- The pause a move causes is small for the processes in these traces (3 to 7 ms with
  today's copy, 0.5 to 1 ms with pre-copy, because their live data is 1 to 30 MiB).
  Pre-copy matters for large processes (vi with 48.5 MiB live: about 28 ms with today's
  copy by the model, about 4 ms with pre-copy).

### 6.6 Growth, leaks and the service manager

A process whose live bytes climb steadily has nothing to reclaim (the `leak` trace: no
policy moves it, correctly). Options, for the owners:

- report it: size and live per process in `procinfo` and `htop` (section 1 says what that
  takes), so a person sees which program grows;
- a memory budget per process or per service with a defined action when exceeded:
  warn, refuse further growth (`malloc` returns NULL), or end and restart it;
- nothing.

The service manager is the natural owner of the per-service part. What this stream would
want from it (an interface sketch, not a design of the manager):

- unit keys in the style of systemd's: `MemoryHigh=` (above this, the service is a
  preferred candidate for a move, and the manager may ask it to compact), `MemoryMax=`
  (above this, the defined action: restart under the unit's `Restart=` rules), perhaps
  `MemoryReclaim=auto|never` (opt out: a service with its own reasons not to pause);
- a way to ask a service to compact: a signal (signals now exist; `SIGUSR1`-style by
  convention, or a dedicated private signal) whose default handler in the libc calls
  `migrate()` at the next system call, or a private call `pmigrate` on another pid that the
  kernel turns into a "move at next system call" request;
- from the kernel: size and live per pid (section 1) and an event or a poll when a process
  crosses a mark.

## 7. The kernel itself (F)

The fork stream found that re-linking every process to a new kernel instance does not work
for parked processes, and that reaching the kernel through a table slot that the host can
re-point works in a prototype. Measured here: the syscall trampoline doing `call_indirect`
through slot 0 of a table (`boot/mem-proto/ktable.mjs`) against today's direct call,
`tools/bench/ab.mjs`, `sysbench`, 8 alternating runs each:

| Row | Node direct (best / median ns) | Node table | Chromium direct | Chromium table |
|---|---|---|---|---|
| getppid | 10.2 / 11.9 | 10.5 / 11.8 | 14.3 / 16.4 | 14.3 / 15.9 |
| read 64 B | 45.9 / 50.7 | 45.7 / 54.3 | 76.6 / 94.0 | 78.7 / 87.2 |
| write 64 B | 17.9 / 21.3 | 18.6 / 22.1 | 23.0 / 29.7 | 23.7 / 26.9 |
| pipe 64 B | 85.2 / 99.8 | 85.0 / 102 | 130 / 158 | 134 / 149 |
| open + close | 155 / 173 | 149 / 180 | 220 / 261 | 225 / 249 |

Load average 2.9 to 4.1 during the runs. The medians differ by -9% to +7% in both
directions: **no cost could be measured.** Making the kernel movable costs nothing on the
hot path. Moving it is a different matter, not built: a new kernel instance with a fresh
memory, the live parts of the kernel heap copied (the heap is first fit, so file data
interleaved with everything else limits what a move returns), the shims re-attached in
the new kernel's table, the table slot re-pointed. Taking file data out of the kernel
(section 4) removes most of the reason to move the kernel at all: without file data the
kernel's memory is small (11.75 MiB at boot in these traces, of which the image is 7.6
MiB and the 1280x720 framebuffer 3.5 MiB).

## 8. Open decisions for the owners

Nothing below is decided. Each line is a choice with its options.

1. **Whether to reclaim process memory automatically at all**: no (a person or a program
   calls `migrate`); yes, with one of the policies of section 6 (fixed, hysteresis, cost
   against benefit, global, combined); yes, only for services, under the service manager.
2. **The policy's parameters** (if automatic): the budget (a fixed number, a share of
   `navigator.deviceMemory`, or none), the minimum gain, the learned wait, the lifetime rule
   (on or off; what "young" and "active" mean).
3. **Pre-copy**: build it (host work, section 3.3) or accept today's pause; only above some
   live size, or always.
4. **The GC nudge**: use it after every drop of a large memory (exit, exec, migrate);
   only under pressure; never (wait for V8 to collect by itself).
5. **File data**: stay in the kernel heap (as now); segments (4.2 option 1); GC arrays (option 2);
   a bounded cache over the store (option 3, needs persistence); a mix (for example the image
   in the store, written files in GC arrays). And separately: how the kernel grows a file
   (doubling as now, or fixed steps).
6. **Movable kernel**: switch the trampoline to the table slot now (no measured cost) so
   the option stays open; or leave it until a kernel move is built.
7. **Live bytes visible in `procinfo` and `htop`**: libc reports them; the kernel reads
   them from a known address; the host reads an export; not at all.
8. **Steady growth**: report only; a budget per process or service with an action (warn,
   refuse, restart); nothing.
9. **Service manager interface** (6.6): which unit keys (`MemoryHigh`, `MemoryMax`, a
   reclaim opt-out), and how a service is asked to compact (a signal or a private call).
10. **Phones**: Chrome on Android likely allows far fewer memories (section 2.2, read, not
    measured). Whether to measure on a real phone before any design that adds memories
    (segments, big buffers, pre-copy).

## 9. How to reproduce

All under `tools/mem-proto/` and `boot/mem-proto/`; nothing runs unless started by hand.

- `node --expose-gc tools/mem-proto/node.mjs EXPERIMENT '{json args}'` and
  `node tools/mem-proto/chrome.mjs EXPERIMENT '{json args}' [--js-flags=...] [--chrome-flags=...]`.
  Experiments (`tools/mem-proto/exp.mjs`): `probe` (what the engine supports), `count`
  (live memories per declaration), `churn`, `copy` (GC arrays, JavaScript, memory.copy),
  `release` (when dropped memory comes back), `churnbig`, `nudge`, `precopy`. In Chromium,
  `pss()` is the proportional set size summed over every process of that Chromium (from
  `/proc/PID/smaps_rollup`); under Node it is the process RSS.
- Traces: `make B=build-trace WARN='-Wall -Wextra -Wno-unused-parameter -DUCOS_MEM_TRACE'`,
  then `SCENARIO=desktop node tools/mem-proto/trace.mjs --build=build-trace
  --script=tools/mem-proto/scenarios.mjs --quiet --out=build-scratch/shots
  --trace=build-scratch/traces/desktop.json` (scenarios: desktop, scroll, vi, shell), and
  `node tools/mem-proto/tracesum.mjs FILE.json [--timeline=PID]`.
- Policies: `node tools/mem-proto/policy.mjs --traces=build-scratch/traces [--pause=warm] [--json]`.
- Kernel table slot: copy the tree, import `TRAMPOLINE_TABLE` from `boot/mem-proto/ktable.mjs`
  in `boot/host.mjs`, replace `{ k: { sys: k.syscall_pid } ...}` by `{ k: { tab: ktab } ...}`
  where `ktab` is a one-entry table set to `k.syscall_pid` after the kernel is instantiated,
  then `node tools/bench/ab.mjs --a=TREE_A --b=TREE_B --runs=8 [--mode=browser]`.

## 10. Sources

Read on 2026-11-26.

- WebAssembly proposals and phases: https://github.com/WebAssembly/proposals
- Memory control proposal: https://github.com/WebAssembly/memory-control/blob/main/proposals/memory-control/Overview.md
- Multibyte array access proposal: https://github.com/WebAssembly/multibyte-array-access
- V8 wasm memory reservation: https://chromium.googlesource.com/v8/v8.git/+/refs/heads/main/src/objects/backing-store.cc
- V8 sandbox size: https://chromium.googlesource.com/v8/v8.git/+/refs/heads/main/include/v8-internal.h
- V8 opcodes (array.copy, array.new_data, array.init_data): https://chromium.googlesource.com/v8/v8.git/+/refs/heads/main/src/wasm/wasm-opcodes.h
- SpiderMonkey huge memory: https://searchfox.org/mozilla-central/source/js/src/wasm/WasmMemory.cpp
- SpiderMonkey reserved-memory limits: https://searchfox.org/mozilla-central/source/js/src/vm/ArrayBufferObject.cpp
- Firefox memory.discard prototype: https://bugzilla.mozilla.org/show_bug.cgi?id=1804310
- JavaScriptCore fast memory: https://github.com/WebKit/WebKit/blob/main/Source/JavaScriptCore/runtime/BufferMemoryHandle.cpp and https://github.com/WebKit/WebKit/blob/main/Source/JavaScriptCore/runtime/OptionsList.h
- The vfs stream's persistence design: `docs/PERSISTENCE.md` in `.worktrees/vfs`.
