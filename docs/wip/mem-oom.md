# Running out of memory in the web browser's JavaScript engine: options

Study for the owners. Options with facts and trade-offs. No recommendation: the owners choose.

Written 2026-12-03 (times from `date`). Every claim carries one of four labels:
**read** (from the code, with file and line), **measured** (by this study, section 2, or by
an earlier note in this folder, named), **documented** (primary source, URL given),
**inference** (reasoning, not checked).

Trees read:

- `$UC_ROOT/.worktrees/web-fix` at 19:37 to 19:46 WET: HEAD `dcdbac5` plus
  uncommitted edits to 40 files (all of `libjs/`, most of `libweb/`, `bin/web/main.c`,
  four docs, the Makefile). Read only. Other agents were editing it, so line numbers below
  can have moved.
- `$UC_ROOT/.worktrees/mem-oom`: my private worktree at `dcdbac5` (the PR head
  commit). It lacks the uncommitted edits. Everything built and run in this study came from
  it. The differences that matter are listed in section 1.5.

## 1. The situation, as read from the code

### 1.1 Where the engine stops the program

- `libjs/mem.c:20-24` (web-fix): `oom()` writes `libjs: out of memory` to stderr and calls
  `abort()`. **read**
- `libjs/mem.c:26-41`: `jm_xmalloc`, `jm_xcalloc`, `jm_xrealloc` call it when the C library
  returns NULL. `jm_alloc` (43-75) calls it when a 64 KiB chunk or a large block cannot be
  had; `jm_realloc`, `tmp_push` (the temporary root stack) and `gc_mark` (the collector's
  gray stack, which grows during a collection) do the same. **read**
- Twelve more sites outside `mem.c` print the same message and abort inline:
  `b_promise.c:14`, `b_map.c:43, 78, 81`, `parse.c:43`, `str.c:281, 341`,
  `vm.c:114, 396, 1169`, `compile.c:469, 642`. **read**
- Two sites raise a catchable `RangeError("out of memory")` instead:
  `b_regexp.c:242` and `283` (`rx_replace_fast`, `rx_match_fast`). `re.c:471` returns a
  pattern error. **read**
- `libweb` has its own stops: 31 lines with a bare `abort()` and no message (for example
  `dom.c:17` in `wbuf_room`, which every `wbuf_put`, `wbuf_putc` and `wbuf_printf` reaches:
  230 call sites; `dom.c:59` `wstrndup`; `layout.c:32-36` the layout arena;
  `style.c:1262` `style_new`; `html.c:172, 179, 606, 686`). **read**
- `abort()` is `libc/src/crt0.c:24`: flush stdio, then `__builtin_trap()`. The trap leaves
  the program as a JavaScript exception caught in `boot/host.mjs:477` (`run()`), which
  calls `k.proc_crashed(pid, 11)`. `kernel/proc.c:222` prints
  `[kernel] pid N (name) killed by signal 11` and ends the process with status 256 + 11.
  So the parent sees "killed by SIGSEGV", the same as for a wild pointer. Nothing tells
  an out-of-memory stop from any other trap. **read**, then **measured** in 2.6: the
  browser with a 1 GiB maximum ended with `[host] pid 2 trapped: unreachable` and
  `[kernel] pid 2 (webcap) killed by signal 11`, with no out-of-memory message at all.
- `bin/web` is one process: window, address bar, history, `libweb`, `libjs`
  (`bin/web/main.c`, 1,093 lines; one window, one document, no tabs). The stop closes the
  window and loses the history. A second `web` window is a second process and is not
  touched. **read**, then **measured** in 2.6: the shell and the desktop went on after
  the browser was killed.

### 1.2 What "cannot grow" means today

- `libc/src/malloc.c:13-23`: `grow()` calls `__builtin_wasm_memory_grow(0, pages)`. If it
  returns -1, `malloc` returns NULL with `errno = ENOMEM` (line 55). No system call is
  involved. **read**
- The kernel has no per-process memory limit of any kind. No `rlimit`, no `RLIMIT_*`, no
  limit field in `struct proc`. Every `ENOMEM` in `kernel/` is about the kernel's own heap.
  **read** (grep over `kernel/` and `abi/abi.h`)
- A program's module declares its own memory with no maximum: `ULDFLAGS` in the Makefile
  (line 17) has no `--max-memory`. **read**; not confirmed on a built module (2.2).
- So the only thing that can say no is the browser's engine: the 65,536 page (4 GiB)
  ceiling of a 32-bit memory, or the browser failing to reserve or commit the pages
  earlier. **inference** from the three facts above; the ceiling was measured in an earlier note (2.2).
- The page limit comes first for what it counts. `libweb/script.c:2049-2071`:
  `HEAP_MAX` is 384 MiB, `NODE_COST` 1,024, and `interrupt_cb` stops the script, with a
  stop no script can catch, when `js_heap_size(rt) + dom_live * NODE_COST` passes it. The
  check runs about every 65,536 VM steps, and sooner once the collector has seen the heap
  over the limit (`rt->over_limit`, `vm.c:674, 1567`). **read**
- What that sum does not count: attribute values and text held by DOM nodes, style
  sheets, the parser's buffers, `wbuf` growth, fetched bodies (`MAX_BODY` 32 MiB each,
  `net.c:23`), decoded images (their own budget: 16 megapixels per image, 32 per page, so
  128 MiB, `image.c:12-13`), and whatever the first-fit allocator cannot reuse. **read**
- The developer's note: the hard stop has never been hit in any run. It was found by
  review. This study did not hit it either: the runs planned for it did not start (section 2).

### 1.3 What the engine already has that the directions can use

- An error convention: `throw_err()` (`value.c:361`) stores the exception in the runtime
  and returns -1; callers pass -1 up. **read**
- An uncatchable stop: the interrupt hook returning 2 sets `rt->terminating`
  (`jsi.h:347`) and unwinding skips every handler. Long built-in loops reach the hook
  through `native_poll` (`jsi.h:383-400`). **read**
- A stress switch: `JS_GC_STRESS` collects very often to expose missing roots
  (`mem.c:356`). **read**
- Fixed limits that throw `RangeError` before asking for memory: strings over
  2^28 - 16 units, dense arrays over 2^26 elements (`docs/JS.md` section 3). **read**

### 1.4 What the machine already has

- Exact size of every process: the per-process copy shim exports `s()`, the memory size
  in pages; the kernel keeps it as `mem_pages` (`kernel/proc.c:210`) and reports it in
  `procinfo` (`syscall.c:194`), `sysinfo` and `/proc/meminfo` (`procfs.c:169-209`). Total
  memory is `navigator.deviceMemory`, 4 GiB when the browser does not say
  (`boot/host.mjs:197`). **read**
- `pmigrate` (private call 522, `kernel/fork.c:132-146`, `libc/src/migrate.c`): the same
  process goes on in a new instance whose memory has the same size but holds only the
  listed ranges, at the same addresses. The call stack is not carried: the new instance
  starts at `__migrate_resume`. All or nothing. **read**. `docs/ARCHITECTURE.md` gives
  about 2 ms for keeping 2 MiB of an 11 MiB memory under Node.
- `execve`, `posix_spawn`, `waitpid`, signals with handlers (run when the program next
  enters the kernel), pipes, AF_UNIX sockets. No shared memory. **read**
  (`docs/ARCHITECTURE.md` sections 5 and 6)
- A build-time stack transform, `tools/wasmfork.c`, which already uses the new
  exception-handling instructions (`try_table`, `throw`) to unwind for `fork()`. It is
  applied only to programs with a `USE_FORK` file (today `forktest`). It refuses the
  legacy exception instructions (line 362) and its comment at line 363 already allows for
  setjmp code in a module. **read**

### 1.5 Committed head against the uncommitted tree

`libjs/mem.c` at `dcdbac5` has no `jm_xmalloc` family, no `jm_adopt`, and no argument
roots. The inline abort sites and the page limit are there. So a run from my worktree would exercise the abort
path through `jm_alloc` and the `libweb` aborts of the committed code, not the newer
wrappers. **read** (`diff` of the two files)

## 2. Measurements

The machine was not free for most of this study. The 1-minute load stayed between 9 and
13 from 19:40, then the laptop ran out of memory at 20:21 (load about 213; the program
the kernel killed, `gap_old` running `cases.js`, was not started by this study). The
project's gate (load under 5, later also 6 GB available) never opened before this
report was called in. So only the small things below ran. **The private build of
`bin/web`, the timing runs and every out-of-memory run did not happen.** The scripts for
them are written and sit beside this file (2.5).

### 2.1 setjmp and longjmp on the exception-handling instructions (ran)

`oom_study_sj.c` with the helpers `oom_study_sjrt.c` and the tag `oom_study_sjtag.s`,
built by `oom_study_build_sj.sh` with the project's flags (`--target=wasm32 -O2
-ffreestanding -nostdlib -fvisibility=hidden`), clang 23.1.5, wasm-ld. **measured**

| Build | Flags added | Size | Exception opcodes (llvm-objdump) |
|---|---|---|---|
| plain, error codes returned through each frame | none | 684 bytes | none |
| sjlj, default | `-mexception-handling -mllvm -wasm-enable-sjlj` | 1,051 bytes | `try`, `catch`, `throw` (legacy) |
| sjlj, legacy asked for | `... -mllvm -wasm-use-legacy-eh=true` | 1,050 bytes | `try`, `catch`, `throw` |
| sjlj, new form | `... -mllvm -wasm-use-legacy-eh=false` | 1,055 bytes | `try_table`, `catch`, `throw` |

- The difference, about 370 bytes, is the three helpers, the tag, the feature section
  and one protected function. It is a fixed cost plus a cost per function that calls
  `setjmp`. How it scales to `libjs` was not measured.
- Both forms instantiated and ran in Node 26.13.1 (V8 14.6): a `longjmp` from the leaf
  of a chain of 8 frames returned through `setjmp` as expected.
- Timing: only a cold smoke run exists (1,000 calls a batch, 8 batches, one process
  each, machine loaded, not gated). Plain, no failure: 178 ns best per guarded call.
  With a `longjmp` on every call: 1,287 ns best (new form), 1,435 ns (legacy). These are
  **not** benchmark figures by the project's rules (too short, loaded machine). They say
  only that one unwind through 8 frames costs on the order of a microsecond, not a
  millisecond. The cost of entering a `setjmp` region that does not fail was not
  separated out. The full run (2,000,000 calls, depths 8 and 64, three repeats) is in
  `oom_study_chain.sh`.
- Not run in Chromium, SpiderMonkey or JavaScriptCore. Not run under JSPI, and not
  through `tools/wasmfork.c`.

Sections 2.1 to 2.4 were written before the measurement chain ran. Its results are in
2.6 and replace the smoke timing of 2.1 and the "did not run" of 2.2 to 2.4.

### 2.2 Which call fails first, and at what size (written before 2.6; what the code says)

- No kernel limit exists (1.2), and the link line gives no maximum. The private build
  that would confirm "no maximum" in the module's memory section did not run
  (`oom_study_memsec.mjs` reads it).
- From the earlier note in this folder (`limits_map.md` lines 105 to 109, **measured**
  there): a 32-bit memory stops at 65,536 pages (4 GiB) in Chromium with "Unable to
  grow instance memory"; three untouched 4 GiB memories fit in one renderer and a
  fourth grew to 52,225 pages.
- So for `bin/web` the first refusal is `memory.grow` returning -1 inside
  `libc/src/malloc.c grow()`, at 4 GiB or earlier when the browser cannot reserve.
  If the device runs out of real memory before that, there is no refusal at all: the
  browser or the operating system ends the tab. Which comes first on a given device
  depends on its free memory. **inference**; not provoked.
- After the 20:21 incident the coordinator's rule is to stop any attempt once a wasm
  memory passes 2 GiB, so the 4 GiB point may not be reached on this machine in any
  case. The planned run uses a copy of the program linked with a 1 GiB maximum
  (`-Wl,--max-memory=1073741824`) to reach the same code path.

### 2.3 The stop itself, 2.4 the desktop afterwards (did not run)

Planned in `oom_study_chain.sh`: `oomtest` (`oom_study_oomtest.c`: `malloc` until NULL,
then `abort()`), then `webcap` (the browser linked with a 1 GiB maximum) on
`oom_study_oom1.html`, a page that copies one 16 MiB string into attributes, which the
page limit does not count; then the same in the desktop with screenshots and the host's
memory over 45 s (`oom_study_desktop_oom.mjs`). None of it ran. What section 1.1 says
about the message, "signal 11" and the other windows is therefore **read**, not
measured, wherever it says "measured (2.3)" or "(2.4)".

### 2.6 Measured afterwards (chain of 2026-12-03, 20:29 to 20:55)

Each step passed the gate (no lock, load under 5, 6 GB available) and ran in a scope
capped at 3 GB. Private worktree `mem-oom` at `dcdbac5`, build `build-oom`: the committed
PR head, so **without** web-fix's uncommitted `jm_x*` wrappers. Host: Node 26
(`tools/run.mjs` and a desktop script), not a browser. One run per case unless said.
Raw files beside this one: `oom_study_data_*`.

Modules (`oom_study_data_modules.txt`, read from the built files):

| Module | Size | Initial | Maximum |
|---|---|---|---|
| `web` | 910,889 B | 18 pages | none |
| `webcap` (web linked with `--max-memory=1073741824`) | 910,895 B | 18 pages | 16,384 pages (1 GiB) |
| `oomtest` | 15,726 B | 17 pages | none |
| `oomcap` | 15,728 B | 17 pages | 16,384 pages |
| `sh` | 140,131 B | 17 pages | none |

So `bin/web` declares no maximum: confirmed.

The browser without a maximum (`oom_study_data_web_2g.log`): a page copying a 16 MiB
string into attributes reached **2,093,312 KiB (about 2.0 GiB)** of wasm memory,
counted by `ps`, and then ended by its own stop at 124 copies, exit 0, shell still
there. Nothing refused it at 2 GiB: the page limit did not count these bytes, as section
1.3 says from the code. The 4 GiB point was not tried (machine rule).

The browser with a 1 GiB maximum (`oom_study_data_webcap.log`, and the desktop run):
- The run ended with `[host] pid 2 trapped: unreachable` then
  `[kernel] pid 2 (webcap) killed by signal 11`. **No "libjs: out of memory" line was
  printed.** So the stop did not come from `libjs/mem.c oom()` (which prints that line
  first, as `oomcap` shows below) but from a site that traps without a message: one of
  libweb's bare `abort()` lines (1.1) or a NULL written through. Which one was not found.
- The shell went on (`shell still here`); the process stays a zombie with 0 KiB.
- In the desktop (`oom_study_data_desktop.json`): host process RSS 116 MiB with the
  desktop up, **1,141 MiB** when the process was gone, then **1,147 to 1,149 MiB for
  all 45 s** sampled after it. The memory of the dead process did not come back within
  45 s under Node with nothing else allocating. RSS fell to 154 MiB only when the run
  ended. The desktop and its terminal went on.

`malloc` alone (`oom_study_data_oomtest.log`):
- No maximum: untouched 64 MiB blocks to 32,818 pages (2 GiB), no failure; stopped by
  the rule.
- 1 GiB maximum: `malloc(64 MiB)` returned NULL with errno 12 at 15,393 pages; smaller
  requests went on succeeding until 16,384 pages; then `memory.grow(1)` returned -1.
  The C library's path from a refused grow to NULL and ENOMEM works as read (1.2).
- Calling the engine's stop after that printed `libjs: out of memory`, then
  `[host] pid 2 trapped: unreachable`, `[kernel] pid 2 (oomcap) killed by signal 11`, and
  the shell printed `Segmentation fault`, exit 139. An out-of-memory stop is reported to
  the user as a segmentation fault.

Baseline of one `web` process (`oom_study_data_baseline.log`,
`oom_study_data_start.jsonl`):
- With a blank page: 4,928 KiB of wasm memory (one `ps` sample).
- Cold start, 7 runs, wall time of boot plus the command, ms, best / median: `true`
  99 / 104; `web --dump-layout` blank page 132 / 139; demo page 234 / 240. So `web`
  adds about 35 ms on a blank page and about 136 ms on the demo page, cold, including
  compiling its 0.9 MB module. Warm starts were not measured.

setjmp and longjmp on the exception instructions (`oom_study_data_sjlj.jsonl`): per
guarded call, ns, best over 3 processes of 7 batches each (5,000,000 calls a batch;
500,000 when failing), Node 26:

| Case | plain (error codes) | new form (`try_table`) | legacy form |
|---|---|---|---|
| depth 0, no failure | 7.3 | 6.3 | 6.6 |
| depth 8, no failure | 30.2 | 16.1 | 16.1 |
| depth 8, longjmp on every call | 31.3 | 504.1 | 499.3 |

- Entering a `setjmp` region that does not fail costs nothing measurable here; through
  8 frames it is faster than passing an error code back through each frame (16 against
  30 ns), because the frames stop checking.
- One unwind through 8 frames costs about **0.5 us**. The smoke figure of 1.3 us in 2.1
  is replaced.

The engine compiled with the exception flags (`oom_study_data_libjs_eh.txt`): 23 objects
of `libjs` at -O2, plain 539,262 bytes, with `-mexception-handling -mllvm
-wasm-enable-sjlj -mllvm -wasm-use-legacy-eh=false` 539,722 bytes (+460), and **0
objects whose disassembly differs**. The flags alone cost nothing; a cost appears only in
functions that call `setjmp`. A linked `web` with the flags was not built.

What 2.6 does not show: Chromium, Firefox or Safari for any of it; the 4 GiB point; the
site that trapped in `webcap`; the same runs with web-fix's uncommitted wrappers; how
long Chromium takes to return the dead process's memory in this case (the earlier
`limits_map.md` measured 25 to 28 s for dropped references in a page, about 0.2 s if new
memories are made); warm start of `web`.

### 2.5 Files

`oom_study_callgraph.py` (ran, section 3.1), `oom_study_sj.c`, `oom_study_sjrt.c`,
`oom_study_sjtag.s`, `oom_study_build_sj.sh`, `oom_study_run_sj.mjs` (ran, smoke only),
`oom_study_gate.sh` (load, memory and lock gate; runs the command in a scope capped at
3 GB), `oom_study_chain.sh`, `oom_study_memsec.mjs`, `oom_study_oomtest.c`,
`oom_study_oom1.html`, `oom_study_desktop_oom.mjs` (written, not run). The private
worktree `$UC_ROOT/.worktrees/mem-oom` holds the uncommitted additions
`bin/oomtest.c`, `bin/oomcap/`, `bin/webcap/`, `rootfs/usr/share/web/oom1.html`; it has
no build directory. Working files: `$UC_ROOT/.track/research/oom-study/`.

## 3. Direction (a): a catchable error, every allocation site unwinds to a throw

### 3.1 Size of the job in this code

Counted on the web-fix sources at 19:39, by compiling every file of `libjs/` and `libweb/`
to LLVM IR at `-O0` (nothing inlined) and walking the direct call graph
(`oom_study_callgraph.py`). **measured**

| | libjs | libweb |
|---|---|---|
| Functions | 1,022 | 702 |
| Functions that can reach `malloc`, `calloc` or `realloc` | 728 | 395 |
| ...of those, returning `void` | 141 | 171 |
| Call sites into a function that can allocate | 4,811 | 2,035 |
| Direct calls of the C library's allocator | 41 | 90 |

- Distance from the allocator, shortest path, in functions: 1: 99, 2: 332, 3: 337,
  4: 238, 5: 96, 6: 18, 7: 3. The longest real chain is longer than 7, since this is the
  shortest path.
- Return types of the 1,123 functions that can allocate: `int` 622, `void` 312, pointer
  169, 64-bit (a `jsval`) 14, floating point 6. The 622 can mostly already return -1 for
  "thrown". The 312 `void` ones have no way to report at all.
- The 28 indirect call sites were not followed, so calls into native functions through
  the builtin tables are not in the 4,811. `bin/web/main.c` was not included (its IR
  failed to build with my include paths); it has 4 direct allocator calls.
- Direct allocator lines and what follows them (a pattern match on the same and the next
  line, so approximate): libjs 40 lines, 36 with a test, 24 of those abort, 12 handle the
  failure some other way, 4 with no test nearby. libweb 89 lines, 66 with a test, 31 of
  those abort, 35 return an error or skip the work, 23 with no test nearby.
- Wrapper call sites in `libjs/*.c` (word match, definitions included): `jm_xmalloc` 10,
  `jm_xcalloc` 5, `jm_xrealloc` 18, `jm_alloc` 18, `jm_realloc` 10, `gc_new` 15,
  `tmp_push` 195.

For scale, QuickJS, which does propagate failure from every site, has about 100 lines
calling its `js_malloc` family and about 1,700 `goto fail` or `goto exception` lines in
one 55,000 line file (the research helper's count on the current source, a measurement,
not a cited figure).

### 3.2 Sites that cannot unwind cleanly as written

- **The collector.** `gc_mark` grows the gray stack while marking. A failure there
  happens with mark bits half set and no caller that can take an error. Ways around it
  exist (reserve the gray stack ahead, or fall back to rescanning the heap), each new
  code in the most delicate part of the engine. **inference** from `mem.c`
- **The root stack.** `tmp_push` has 195 call sites, all written as if it cannot fail.
- **The throw itself.** `throw_err` formats a message, makes a string and an error
  object: three allocations, at the moment none can be had. Engines that throw keep an
  object ready (Duktape's "double error" object, MuJS and SpiderMonkey throw a constant
  string). **documented**, section 8.
- **Tables mid-rehash.** `b_map.c:78-81` reallocates four parallel arrays; if the second
  fails after the first succeeded, the capacities disagree. The atom table (`str.c:281,
  341`) and shape transitions (`obj.c`) are the same kind.
- **The compiler and parser.** `parse.c:43` is an arena, `compile.c:469, 642` are
  context stacks. They can be abandoned as a whole, which makes them the easier class.
- **libweb outside any script.** The HTML tree builder, the cascade and layout run with
  no script on the stack. There is nobody to throw to: the unit that can be given up is
  the page.
- **Testing.** A path that is taken only when memory runs out is taken never in normal
  runs. SpiderMonkey has `oomTest()`, which fails each allocation in turn; **documented**
  (section 8). The same would be needed here for about 6,800 call sites. The tree has the
  pattern (`JS_GC_STRESS`) but not this tool.

### 3.3 Variants

- **a1. By hand, C return values.** Every one of the 4,811 + 2,035 sites checks and
  returns. Cost: code size (each site gains a test and branch; not measured), speed (a
  predicted branch per site; QuickJS lives with it), and the largest bug surface of all
  the directions: each missed site is a NULL dereference, each wrong cleanup a leak or a
  double free. What it gives: a script can catch the error, the page and the browser
  survive. What it leaves: a page that catches and retries stays at the edge; `libweb`
  still needs a page-level exit; the process still holds the memory (section 7).
- **a2. An unwinding primitive, then one catch point.** The allocation wrappers jump
  instead of returning. Section 3.4.
- **a3. Only the large, variable-size requests are made catchable.** The two regex fast
  paths already do this. The sites that ask for a size a script controls are few (string
  builder, dense array growth, typed buffers, attribute and text copies in `libweb`);
  the thousands of small fixed-size sites stay as they are. Leaves: death by many small
  allocations, which is exactly what the page limit already catches when it counts them.

### 3.4 Can setjmp and longjmp exist on this platform?

Yes, in three ways. None is in the tree today (`CLAUDE.md`: "no setjmp/longjmp").

**(i) On the WebAssembly exception-handling proposal.** clang lowers `setjmp`/`longjmp`
when given `-mexception-handling -mllvm -wasm-enable-sjlj`. The program supplies three
small helpers (`__wasm_setjmp`, `__wasm_setjmp_test`, `__wasm_longjmp`) and one tag
(`__c_longjmp`). I wrote them: 3 functions in 4 lines of C, plus 3 lines of assembly
for the tag (`oom_study_sjrt.c`, `oom_study_sjtag.s`). It built and ran with this
machine's clang 23.1.5 and wasm-ld, with the project's flags. **measured** (2.1, a small test, not the engine)

- Only functions that call `setjmp` change. Other code is compiled exactly as before,
  because C has no destructors to run. **inference** from how the lowering works;
  the size figures in 2.1 agree.
- clang 23.1.5 emits the legacy instructions (`try`, `catch`) by default and the new
  ones (`try_table`) with `-mllvm -wasm-use-legacy-eh=false`. **measured** (2.1).
  `tools/wasmfork.c` refuses the legacy ones, so a forking program would need the new
  form. **read**
- Browser support. **documented**
  (https://github.com/WebAssembly/website/blob/main/features.json): legacy form Chrome
  95, Firefox 100, Safari 15.2; `try_table` form Chrome 137, Firefox 131, Safari 18.4,
  Node 24.15. The proposal is finished (phase 5, WebAssembly 3.0;
  https://github.com/WebAssembly/proposals/blob/main/finished-proposals.md). The legacy
  form is marked inactive.
- What it gives the engine: `oom()` becomes `longjmp` to a point set where the host
  enters the engine (running a script, firing an event, a timer). The 6,800 sites stay
  untouched.
- What it does not give: C has no cleanup on the way. Every structure that was being
  changed between the `setjmp` and the failure stays half changed, and every block
  allocated on the way is lost. So the only safe thing at the catch point is to drop
  the whole runtime and document without walking them. `js_free` and `doc_free` walk
  them. Dropping without walking needs the page's blocks to live in a region of their
  own that can be thrown away as one piece (a per-page heap inside the same memory).
  That is new allocator work in `libc` or `libjs`/`libweb`. **inference**
- Bearing on Linux userland: setjmp and longjmp are part of what Linux programs expect
  from a C library (shells, interpreters, libpng, error paths of many tools). wasi-libc
  ships exactly this mechanism as `libsetjmp` since wasi-sdk 22. **documented**
  (https://github.com/WebAssembly/wasi-libc/blob/main/libc-top-half/musl/src/setjmp/wasm32/rt.c,
  https://github.com/WebAssembly/wasi-sdk/blob/main/SetjmpLongjmp.md). So this piece is
  on the path to the owner's objective whether or not the engine uses it.

**(ii) By a stack transform**, as `tools/wasmfork.c` does for fork, or as Binaryen's
Asyncify does. Every function that can be on the stack is instrumented to unwind by
returning. Asyncify's documented cost is "around 50% larger on average" and slower in
proportion (https://kripken.github.io/blog/wasm/2019/07/16/asyncify.html). **documented**.
The cost of wasmfork's own transform on `bin/web` was not measured here.

**(iii) By the host, after the trap.** A trap does not destroy the instance or its
memory. `boot/host.mjs:477` could, instead of `proc_crashed`, call an exported entry of
the same instance on a fresh stack, the way `__migrate_resume` is entered after a
migration. This is the machine doing the unwinding: the equivalent of a SIGSEGV or
SIGABRT handler that does not return to the faulting code. No compiler feature and no
browser feature beyond what the host uses now. The same limit as (i) applies: memory is
as the failure left it. Not built, not measured. **inference**

## 4. Direction (b): a reserve released on failure

How it would work here: the engine (or `web`) allocates a block at start. `oom()` frees
it, sets a flag, and retries the allocation once. The flag makes the next interrupt
check stop the script with the existing uncatchable stop (`rt->terminating`), the way
`rt->over_limit` already shortens the wait at `vm.c:674` and `1567`. `web` then drops
the page, shows an error page, and takes the reserve again. Code touched: `oom()` and
the three wrappers in `mem.c`, the flag check beside `over_limit`, `interrupt_cb`, and a
page-level exit in `bin/web/main.c`. Tens of lines. **inference**

Facts that bound it:

- **Size.** Between the failure and the stop the engine keeps allocating. With the flag
  the wait is at most one loop iteration or call in bytecode, and one `native_poll`
  period inside a long builtin. Small fixed-size requests in that window are small in
  total. One request sized by the script is not: a string can be 2^28 units and a dense
  array 2^26 elements (512 MiB). No reserve covers that, so the large variable requests
  need (a3) beside it. The reserve also has to cover dropping the page and drawing the
  error page. How much that is was not measured (section 2).
- **It must be touched memory.** Pages that were grown but never written are not
  committed by the browser's operating system. A reserve that is only reserved address
  space can fail at the moment it is used, and that failure is the tab dying, not a
  NULL. So the reserve costs its full size in real memory for the life of the process.
  **inference** (Linux overcommit, documented in
  https://github.com/torvalds/linux/blob/master/Documentation/mm/overcommit-accounting.rst)
- **Fragmentation.** The C library's `free` puts the reserve on one address-ordered
  first-fit list (`malloc.c`). A request larger than the reserve still fails.
- **The second failure.** Before the reserve is taken back, the next failure is the
  abort of today. After the page is dropped, the freed blocks are on the free list, so
  taking it back succeeds without growing. **inference**
- **libweb outside scripts.** Parsing, the cascade and layout have no interrupt check
  of their own apart from `web_stopped()` between loading steps
  (`bin/web/main.c:448`). A failure in the middle of layout would run on the reserve
  until the stage ends. How much a stage can ask for is not bounded.
- **What it does not solve.** The process keeps every page it ever grew to. It does
  nothing when the limit is the browser's (the tab is killed from outside). The stop is
  not catchable by the script, which is the same as the page limit today.
- **Linux userland.** No bearing. It is private to the engine. Linux programs that do
  this (a "rainy day" block) do it the same way.

Comparison: Node gives a worker 16 MiB more heap inside V8's near-heap-limit callback
"to let it finish rather than crash hard", then ends the worker. **documented**
(https://github.com/nodejs/node/blob/main/src/node_worker.cc)

## 5. Direction (c): the page as its own process

One instance and one memory per process is the rule of this machine, so the fit is
direct: a page process is a `spawn`. Ending it is also the only way its memory goes back
to the browser. Measured earlier in this project (`limits_map.md` line 97): dropped
memories stay about 25 to 28 s when nothing else allocates, about 0.2 s when new
memories are made, and at once when a Worker is terminated.

What exists today: each `web` window is already its own process. What does not exist:
anything that outlives the page inside a window.

Memory per page process and start time per page were not measured (section 2). Known from `docs/STATUS.md` line 85: a process start costs about 72 to 80 microseconds warm under Node and 125 to 190 in Chromium, over 1 ms cold, before the program does anything; the host caches compiled modules (`boot/host.mjs:388-391`).

Variants:

- **c1. A supervisor and a child, same program.** `web` starts `web --page URL` with
  `posix_spawn` and waits. When the child ends by a signal, the supervisor starts a new
  child on an error page. The child is the window manager's client, so the window closes
  and a new one opens (the tiling layout moves twice). History has to live in the
  supervisor (a pipe from the child) or it is lost. Code: on the order of 100 lines in
  `bin/web/main.c`; nothing in `libui`, the wm, the kernel. Cost: one more process
  (its memory is the small supervisor), one more start. Leaves: a visible close and
  reopen; form contents and scroll position are lost.
- **c2. A shell process that owns the window, a page process that draws.** The page
  process sends pixels to the shell over a socket pair; the shell forwards input. The
  window protocol already has the shapes: `PRESENT` (a rectangle of pixels), `EVENT`
  (`struct uip_event`), `CONFIGURE` (`libui/uiproto.h`, 56 lines). The shell is then a
  small compositor for one client. Cost: every frame is copied twice through the kernel
  instead of once (there is no shared memory); the address bar, status line, title,
  hover link, history, the drop-down list of `<select>` (`dd` in `main.c`) and the
  clipboard each need a message. Network stays as it is: the page process opens its own
  sockets (`libweb/net.c:265`). Script-to-DOM calls stay inside the page process. Gives:
  the window, address bar and history survive; the shell can show "this page ran out of
  memory" in place. Code: a new protocol and a split of the 1,093 lines of `main.c`.
- **c3. The window manager does the embedding.** A new message lets one client's
  surface sit inside another's window, or lets a window outlive its client until
  another connects. Changes `uiproto.h`, `libui/ui.c` and `bin/wm`. One copy per frame
  as today. Every other program could use it.
- **c4. The engine in one process, layout in another.** Script-to-DOM calls cross a
  process boundary. `libweb/script.c` has 49 native functions that take the runtime, and
  wrappers that the collector marks and finalizes through hooks (`node_mark`,
  `node_finalize`, lines 106-166). Each DOM call becomes a round trip through the
  kernel with two process switches, and object identity and collection have to work
  across it. **inference**: the costliest variant; no engine in section 8 is built this
  way.
- **Per page, per site, per window.** Per page (a new process on every navigation)
  returns all memory at every navigation and pays a start each time. Per site keeps the
  process while the origin stays, so a site that leaks keeps its memory until the user
  leaves it. Per window is today.
- **c0'. No second process: `execve` or `pmigrate` on navigation.** Not isolation, but
  it gives the memory back at each navigation with the same pid. Section 7.

What (c) does not solve in any variant: the page that ran out still dies with
everything in it. It also adds nothing against the browser's own ceiling, except that
dead pages no longer hold memory.

Linux userland: this is the model Linux browsers use (a process per site, section 8),
built from spawn, pipes, sockets and wait, all of which a Linux program expects. They
use shared memory for pixels, which this kernel does not have.

## 6. Direction (d): telling a process it is near its limit

### 6.1 Today

Nothing. No limit, no notice. `memory.grow` is an instruction the program runs on its
own memory: the kernel is not asked and not told. It can read the size afterwards
(1.4). `sysinfo` and `/proc/meminfo` report device memory minus the sum of all process
sizes. **read**

### 6.2 What a WebAssembly kernel knows, and does not

- Knows: the exact size of every process's memory at any moment, with no shared pages,
  no page cache and no copy-on-write to blur it. The fixed ceilings: 4 GiB per 32-bit
  memory; about 15.2 GiB over all memories of one Chromium renderer
  (`limits_map.md` line 101). **measured** earlier
- Knows: `memory.grow` does not run a collection before failing, while
  `new WebAssembly.Memory` does (`limits_map.md` line 122). So a grow can fail while
  the memories of dead processes are still waiting to be collected.
- Does not know: how much of a memory was ever written (so how much is real), how much
  the device has left (`navigator.deviceMemory` is a coarse figure), or when the
  browser will kill the tab. It cannot take pages back, swap, or stop a grow.

### 6.3 Ways to have a limit

- **d1. A maximum in the module's memory.** Set at link time (`--max-memory`, one line
  per program; prepared for 2.3, not run) or by the host rewriting the memory limits when it
  loads a program. The engine then enforces it: the program cannot grow past it by any
  means. Fixed for the life of the instance. This is `RLIMIT_AS` enforced by the
  machine. **inference**: not run
- **d2. `malloc` asks the kernel before it grows.** A `brk`-like call in
  `libc/src/malloc.c grow()`. One system call per grow (a grow is at least 64 KiB, so
  rare). The kernel can then apply `RLIMIT_DATA`/`RLIMIT_AS`, return `ENOMEM`, and keep
  totals. A program that calls `memory.grow` itself escapes it, so alone it is advisory.
  A Linux program's `brk` and `mmap` go through the kernel in any case, so for that
  userland the hook is already where Linux puts it. **inference**
- **d3. Retry after a forced collection.** On a failed grow, the C library tells the
  host, the host makes and drops a small memory (which runs the collection), and the
  grow is tried once more. Aimed at the case in 6.2 where dead processes still hold
  memory. Not built; the collection it relies on took about 0.2 s in the earlier
  measurement.

### 6.4 Ways to give notice

- **d4. The program watches itself.** `interrupt_cb` can read
  `__builtin_wasm_memory_size(0)`, which is exact and costs nothing, or a "bytes in
  use" counter added to `malloc`. That catches everything the page limit does not
  count (1.2). The memory size never goes down, so after one large page a limit on it
  stays reached until the process is replaced (section 7); a limit on bytes in use does
  not have that problem but does not see fragmentation. Checks are only made where the
  hook is called: during scripts, not during parsing or layout.
- **d5. A signal.** The kernel has signals with handlers. It could send one when a
  process passes a share of its limit. Linux has no standard signal for this; programs
  would have to be written for it.
- **d6. Files a Linux program already reads.** `/proc/meminfo` exists. Linux adds
  `memory.high`, `memory.max` and `memory.events` per cgroup ("Going over the high
  limit never invokes the OOM killer"), and pressure files with poll triggers
  (`/proc/pressure/memory`). **documented**
  (https://github.com/torvalds/linux/blob/master/Documentation/admin-guide/cgroup-v2.rst,
  https://github.com/torvalds/linux/blob/master/Documentation/accounting/psi.rst).
  Programs that use them are few and specific (systemd-oomd, Android's lmkd).
- **d7. A kernel policy that kills.** Linux's OOM killer picks by badness, adjustable
  per process with `oom_score_adj` (-1000 to 1000). **documented**
  (https://github.com/torvalds/linux/blob/master/Documentation/filesystems/proc.rst).
  Here the kernel could end the largest process, or a page process before a shell,
  when the total nears a ceiling it knows. It needs (c) to have something small to
  kill.

What Linux userland understands without being changed: `ENOMEM` from `brk`/`mmap`
under `RLIMIT_AS` or `RLIMIT_DATA` (getrlimit(2):
https://git.kernel.org/pub/scm/docs/man-pages/man-pages.git/plain/man/man2/getrlimit.2),
and being killed. Most programs treat `malloc` returning NULL as fatal. Notice before
failure is something only a few programs listen for, on any system. **documented** for
the mechanisms; the "most programs" part is **inference**.

What (d) does not solve by itself: a limit only moves where the failure happens. The
program still needs one of (a), (b) or (c) to do something other than die.

## 7. Direction (e): memory that never shrinks

- A stopped or left page costs its peak for as long as the process lives. A `web` that
  once showed a 300 MiB page holds 300 MiB of address space, and as much real memory as
  was written, until its instance is dropped. **read** (`ARCHITECTURE.md` section 6)
- The collector in `libjs` is mark and sweep and does not move objects (`mem.c`). Freed
  small blocks go to per-size lists inside 64 KiB chunks; the chunks themselves go back
  to `malloc` only in `js_free` (`mem.c:434`). **read**
- What a collector inside such a memory can do: reuse. What it cannot do: return.
  Compaction would lower the high-water mark of the next page, not give back the
  current one. The pages above the live data stay committed once written.
- **Replacing the process is the only return.** Three ways exist in the tree:
  1. End it (direction c).
  2. `execve` of itself on navigation: same pid, new instance. The window connection
     is opened close-on-exec (`libui/ui.c:156`) and its state is in memory, so the
     window would be made again unless that is changed. **read**
  3. `pmigrate` (1.4): same pid, same descriptors, same addresses, only the live
     ranges copied. For `web`: after `doc_free` and `js_free` on navigation, call
     `migrate_call(fn)` and go on in a memory where the freed space was never written.
     The main loop has to be restartable from globals, since the stack is not carried.
     While it runs, both memories exist. Not tried on `web`.
- **At the moment of failure**, `pmigrate` needs a list of what to keep. If the page's
  blocks and the shell's blocks are mixed in one heap, the page first has to be freed
  by walking it, which is the unsafe step of 3.4. If the shell's state lives in its own
  ranges (static data plus a small region), the migration can keep only those and drop
  the page without touching it. That combines 3.4 (iii) with this: trap, host calls
  the resume entry in a fresh memory, the browser window goes on with an error page.
  It needs a new memory of the same declared size at a moment when memory is short;
  when that fails the call returns and the old instance goes on. **inference**; not built.
- Linux userland: Linux programs return memory with `munmap` and `madvise`. A port has
  to map those onto something. `docs/LINUX-BINARIES.md` line 555 already notes that
  `pmigrate` would fit the engine there. **read**

## 8. Direction (f): what others do (comparison only)

All **documented** unless marked. Sources are the engines' own repositories.

| Engine | On allocation failure | Script can catch it | Reserve or last effort | Limit hook |
|---|---|---|---|---|
| V8 | Fatal: `FatalProcessOutOfMemory` after 4 ineffective mark-compacts ("Ineffective mark-compacts near heap limit") | No. A few size checks have their own messages ("Invalid string length", "Array buffer allocation failed"); that they are RangeErrors was not confirmed from source | Last-resort full collection | `AddNearHeapLimitCallback`: may return a larger limit; `SetOOMErrorHandler` |
| SpiderMonkey | `ReportOutOfMemory` throws the constant string "out of memory", no object is made | Yes (it is a catchable exception status) | "Last ditch" shrinking collection, one retry; regions marked `AutoEnterOOMUnsafeRegion` crash instead | `JSGC_MAX_BYTES`; `oomTest()` fails each allocation in turn for testing |
| JavaScriptCore | `throwOutOfMemoryError`: RangeError "Out of memory" for engine objects; `fastMalloc` "calls CRASH() if an allocation fails" | Partly | `MemoryPressureHandler::shrinkOrDie` | Memory kill callback |
| QuickJS | `js_malloc` returns NULL after `JS_ThrowOutOfMemory`; every caller checks | Yes (InternalError) | `in_out_of_memory` flag stops recursion and skips the backtrace | `JS_SetMemoryLimit`, custom allocator in `JS_NewRuntime2` |
| Duktape | Collects and retries up to 10 times (emergency mode from the 3rd), then throws by longjmp | Yes | Fixed "double error" object when making the error fails | Fatal handler when nothing catches |
| MuJS | `js_outofmemory` pushes a literal string and longjmps | Yes | Nothing allocated to throw | `js_setlimit`, custom allocator; panic then abort when nothing catches |
| JerryScript | Collects with rising pressure (low, high, full), then `jerry_fatal(JERRY_FATAL_OUT_OF_MEMORY)` | No | The pressure levels | Fixed heap (512 KiB default) |

Sources: https://github.com/v8/v8/blob/main/src/heap/heap.cc,
https://github.com/v8/v8/blob/main/include/v8-callbacks.h,
https://github.com/mozilla-firefox/firefox/blob/main/js/src/vm/JSContext.cpp,
https://github.com/mozilla-firefox/firefox/blob/main/js/src/gc/Allocator.cpp,
https://github.com/mozilla-firefox/firefox/blob/main/js/public/GCAPI.h,
https://github.com/WebKit/WebKit/blob/main/Source/JavaScriptCore/runtime/Error.cpp,
https://github.com/WebKit/WebKit/blob/main/Source/WTF/wtf/FastMalloc.h,
https://github.com/bellard/quickjs/blob/master/quickjs.c,
https://github.com/svaarala/duktape/blob/master/src-input/duk_heap_memory.c,
https://github.com/svaarala/duktape/blob/master/src-input/duk_error_throw.c,
https://github.com/ArtifexSoftware/mujs/blob/master/jsrun.c,
https://github.com/jerryscript-project/jerryscript/blob/master/jerry-core/jmem/jmem-heap.c.

Two families show: the engines that throw are either small and check every site
(QuickJS) or use longjmp (Duktape, MuJS). The large ones treat most failures as fatal
and rely on the process boundary.

Browsers:

- Chromium: a process per site on desktop. "Chromium configures its memory allocators
  to prefer crashing rather than returning nullptr"; PartitionAlloc: "Kill the process.
  This is important for security since most of code does not check the result of memory
  allocation." Blink turns V8's out-of-memory report into `OOM_CRASH`. The tab shows a
  crash page. (https://github.com/chromium/chromium/blob/main/docs/process_model_and_site_isolation.md,
  https://github.com/chromium/chromium/blob/main/docs/memory/oom.md)
- Firefox: one content process per site with Fission
  (https://firefox-source-docs.mozilla.org/dom/ipc/process_model.html).
- WebKit: a WebContent process per view; `tryReloadAfterProcessTermination` reloads
  once after it dies; a termination reason `ExceededMemoryLimit` exists
  (https://github.com/WebKit/WebKit/blob/main/Source/WebKit/UIProcess/WebPageProxy.cpp).

WebAssembly C libraries:

- Emscripten: with memory growth on, `malloc` returns NULL; with it off the default is
  `ABORTING_MALLOC` (abort). `emscripten_resize_heap` retries with smaller steps.
  (https://github.com/emscripten-core/emscripten/blob/main/src/settings.js)
- wasi-libc: `sbrk` returns -1 with `ENOMEM` when `memory.grow` fails; a negative
  increment aborts with the comment "WebAssembly doesn't support shrinking linear
  memory." (https://github.com/WebAssembly/wasi-libc/blob/main/libc-bottom-half/sources/sbrk.c)
  This is what UC.OS's `malloc` does too.

Notice before the kill, on other systems: Android (`onTrimMemory`, lmkd on pressure
files, https://source.android.com/docs/core/perf/lmkd), iOS
(`didReceiveMemoryWarning`).

## 9. The directions side by side

| Direction | Page survives | Browser window survives | Code touched | Speed | Memory | Leaves unsolved | Linux userland |
|---|---|---|---|---|---|---|---|
| Today | no | no | none | none | none | all of it; status is "signal 11" | n/a |
| a1 every site returns failure | yes, script can catch | yes | about 6,800 call sites in libjs and libweb, 312 void functions, the collector | a branch per site | none | memory stays; needs fault-injection tests; libweb needs a page exit | none (private to the engine) |
| a2 longjmp from the wrappers (3.4 i) | no (page dropped) | yes | 3 helpers, a tag, build flags, catch points, a per-page region to drop | not measured properly; an unwind is on the order of 1 microsecond (2.1) | a region allocator's overhead | state between set and jump is unusable; memory stays | setjmp/longjmp is needed for it anyway |
| a2 by the host after the trap (3.4 iii) | no | yes | `host.mjs run()`, a kernel entry, a resume export, a per-page region | none until it happens | same | same as above | maps to a fault handler that does not return |
| a3 large requests throw | for those requests | for those requests | a few sites | none | none | many small allocations | none |
| b reserve + the uncatchable stop | no (script stopped, page dropped) | yes, when the reserve covered it | tens of lines in `mem.c`, `vm.c`, `script.c`, `main.c` | none | the reserve, always committed | one huge request; libweb stages; second failure; memory stays | none |
| c1 supervisor + child | no | reopens | about 100 lines in `main.c` | one more process start per window | a small supervisor | window closes and reopens | plain spawn and wait |
| c2 shell + page process | no | yes | new protocol, split of `main.c` | a second pixel copy per frame | a second process's baseline | the page still dies | the usual browser model; lacks shared memory |
| c3 embedding in the wm | no | yes | `uiproto.h`, `libui`, `wm`, `main.c` | as today | as c2 | the page still dies | n/a (own window system) |
| c4 engine apart from layout | DOM survives, script dies | yes | all of `script.c` | a kernel round trip per DOM call | two processes | identity and collection across processes | n/a |
| d1 module maximum | no | no (alone) | one link flag or a host rewrite | none | none | only moves the failure | RLIMIT_AS |
| d2 malloc asks the kernel | no | no (alone) | `malloc.c`, one syscall | a syscall per grow | none | advisory; only moves the failure | brk/mmap + RLIMIT_DATA, ENOMEM |
| d4 program watches its own size | no (script stopped) | yes, when checked in time | `interrupt_cb`, maybe a counter in `malloc` | a read per check | none | parsing and layout are not checked; memory.size never drops | none |
| d5 to d7 notice or kernel kill | no | with (c) | kernel, procfs | none | none | needs listeners | signals, cgroup files, oom_score_adj |
| e exec or pmigrate on navigation | n/a | yes | `main.c` restartable; libui for exec | a pause per navigation (about 2 ms per 2 MiB kept, earlier measurement) | two memories during the move | nothing at failure time unless the page heap is separable | munmap/madvise have to map to something |

## 10. Which directions combine

- (d1) or (d4) with anything: they decide where the failure happens; the others decide
  what happens then. With no limit the failure point is the browser's, and part of the
  time that is the tab being killed, which nothing inside can handle.
- (b) with (a3): the reserve covers small requests until the stop; the few large
  requests fail by themselves. (b) with (d4): the stop comes before the reserve is
  needed in most runs, and the reserve is the net under it.
- (c2) or (c3) with (d7): a kernel that ends the page process before the shell.
- (c) with (e): a page process that ends gives its memory back, so (e) is not needed
  for pages; it still matters for the shell and for any long-lived program.
- (a2) with a per-page region and (e): drop the region, or migrate keeping only the
  shell's ranges.
- (a1) stands alone and makes (b) unnecessary for the engine, but not for libweb.
- Unwinding by exceptions (3.4 i) and fork by `wasmfork` both use the exception
  instructions. A program using both needs the new form (`try_table`).

## 11. Not verified

- Measured in 2.6 under Node, one run each: the stop with a 1 GiB maximum, the message
  (none), the exit status (signal 11, shown as a segmentation fault), the desktop going
  on, the memory not coming back in 45 s, the module having no maximum, the baseline
  memory and cold start of `web`, setjmp timing and the flags' cost on `libjs`.
- Still not verified: any of that in a browser; the 4 GiB point; which site trapped in
  `webcap`; the same with web-fix's uncommitted wrappers; warm start of `web`; setjmp
  under JSPI and through `wasmfork`.
- The code size and speed cost of checking every allocation site (a1).
- The call graph ignores 28 indirect call sites and `bin/web/main.c`; the "test nearby"
  counts are a text pattern, not an analysis.
- The web-fix tree was being edited while read; counts are as of 19:38 to 19:46.
- From the web research, marked unconfirmed by the helper: that V8's size errors are
  RangeErrors; the Gigacage failure behaviour; jetsam as the killer of WebKit's content
  process; Chrome and Safari release dates for exception handling; LLVM `main`'s default
  form (this machine's clang 23.1.5 was measured: legacy); whether Asyncify has been used
  for setjmp. `navigator.deviceMemory` being a coarse figure is from memory, no source
  fetched. The status of any proposal that would let a wasm memory give pages back was
  not looked up.
- Host-level resume after a trap (3.4 iii), a per-page region allocator, and `pmigrate`
  on `web` are designs on paper: none was built.
