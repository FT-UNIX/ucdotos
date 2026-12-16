# cc: our own C compiler and linker

- **Branch / worktree:** `feat/c-compiler` in `.worktrees/cc`
- **Owner:** agent of the development stream
- **State:** ready for review (uncommitted in the worktree)
- **Updated:** 2026-11-26 08:45
- **Next step:** owners: decisions listed below; then speed benchmarks on a quiet machine (bench/run.sh, Doom timedemo), and the fork-compatibility change if wanted
- **Waiting on:** nothing

## Done so far
- `bin/cc/` (preprocessor, parser, wasm back end, object writer, driver) and `bin/ld/` (linker with archive reader), all new code, about 9,000 lines of C. Builds natively and with the project Makefile (cc 212 KB, ld 56 KB as UC.OS programs).
- Objects are the tool-conventions relocatable format: wasm-ld accepts cc's objects, our ld accepts clang's objects and archives (libc.a as built by clang is linked as is).
- Inside UC.OS: `cc hello.c -o hello && ./hello` works (run.mjs, console).
- Test suite `bin/cc/tests/run.sh`: 31 programs, all pass, output compared with the same program built by clang; includes mixed objects (half clang, half cc) to check the ABI. Random expression campaign: 45 programs x 150 expressions, 0 differences.
- `libctest` built by cc + our ld, run in UC.OS: 290 checks, 0 failed. `ktest` built by cc: 66 of 66.
- Makefile: new rule ships /usr/include, /usr/lib/cc/include, /usr/lib (libc.a, libui.a, libgfx.a, crt0) when cc is in PROGS. Size not measured yet.

## Needs from others
- fork stream (tools/wasmfork.c): finding, not yet a request. wasmfork needs an empty operand stack at every block/loop/if/else/end. cc's output does not guarantee that today: a ?: or && inside a larger expression (for example an argument after another argument, or the value of a store) is an `if` with values below it on the stack. Options: (1) cc spills the pending operands to locals before such an `if` (work in gen.c, some code growth); (2) wasmfork accepts non-empty stacks. Until then, programs built by cc should not be given USE_FORK. ld now supports `--export=__stack_pointer` (exports the global), which the fork Makefile change passes.

## Assumptions and questions for the owners
- Design option A (relocatable objects + our own linker), assumed; alternatives B (whole-program compile) and C (private object format) in the final report.
- Tool names `cc` and `ld`; no `gcc` alias yet. Owners to decide.
- Paths: headers /usr/include, compiler headers /usr/lib/cc/include, libs /usr/lib. sys/syscall.h is installed with its abi.h include rewritten to `<ucos/abi.h>` (abi.h at /usr/include/ucos/abi.h).
- crt0 choice (main with 2 or 3 args) is done by ld with `--crt0=A,B` (UC.OS-specific option).
- long double: binary128 storage and passing like clang; arithmetic calls compiler-rt helpers that libc does not have (same as clang).
- goto and Duff's device: functions with labels are flattened into a state loop (only the statements that contain labels).

## Documentation notes
(Facts the shared docs should state. The worktree also has edits to ARCHITECTURE.md 13.1,
DEVELOPMENT.md section 4 and STATUS.md made before the docs rule changed; they are left
as they are for the documents stream to reconcile.)
- **What exists:** `bin/cc/` (cc: util.c lex.c pp.c type.c parse.c gen.c wasm.c listing.c main.c, cc.h; freestanding headers in bin/cc/include/) and `bin/ld/ld.c`. Both are UC.OS programs built by the Makefile like any directory program, and build natively (`sh bin/cc/tests/build.sh B`).
- **Usage inside UC.OS:** `cc hello.c -o hello`, `cc -c`, `-E`, `-S` (readable listing, not assemblable), `-I -D -U -L -l -Wl, -o`, `-M -MM -MD -MMD -MF -MT -MP`, `-O*`/`-g`/`-f*`/`-m*` accepted and ignored, `-Wall -Werror -w`, `-std=` (C++ rejected), `-x c`, `-` for stdin, `--sysroot=DIR`, `--ld=PATH`, `-v`. `-shared` and `-pthread` are rejected with a message. One translation unit per process: extra .c files are compiled by cc running itself again.
- **ld:** `ld -o OUT --crt0=A,B objs... -L dir -l name`, `-e/--entry`, `-z stack-size=N` (default 1 MiB, stack first), `--export=NAME`, `-u NAME`, `--whole-archive`/`--no-whole-archive`, `--no-gc-sections`, `--allow-undefined`, `-s`. Unused functions and data are dropped (like wasm-ld --gc-sections). `--crt0=A,B` uses B when main takes three arguments. Output: imports host.syscall and host.block, exports memory and _start, a name section for traps.
- **Object format:** tool-conventions relocatable wasm (`linking` v2, `reloc.CODE`, `reloc.DATA`, padded LEBs, target_features). wasm-ld accepts cc objects; ld accepts clang objects and the clang-built libc.a. Verified by `bin/cc/tests/run.sh B wasm-ld` and the mixed test (`bin/cc/tests/mix/`).
- **ABI (same as clang wasm32, verified by mixed-object tests):** ILP32, long long and double 8 bytes, long double 16 bytes binary128 (storage and passing only; arithmetic calls compiler-rt helpers our libc lacks), char signed, wchar_t int, size_t unsigned long, intptr_t long. Single-scalar structs pass/return as the scalar; other structs and unions by pointer to a caller copy, returned through a hidden first pointer; empty structs dropped. Varargs: caller frame area, natural alignment, aggregates as pointer to a copy, pointer passed as hidden last argument; va_list is char *. int main(void) becomes __original_main plus main(argc, argv).
- **Code generation:** non-address-taken scalars in wasm locals; frame on __stack_pointer (16-byte aligned) for arrays, structs, address-taken locals; leaf functions do not move SP. if/loops/switch structured (dense switch: br_table; sparse: br_if chain). goto and Duff's device: functions with jump targets are flattened into a br_table state loop, only the statements containing targets. Each function generated twice (pass 1 learns frame size and state numbers). Float to int uses the saturating trunc_sat instructions. Small copies (up to 32 bytes) become loads and stores; memcpy/memset/memmove calls with the standard prototype become memory.copy/memory.fill; multiply by power of two becomes a shift; simple loop conditions are rotated.
- **Yield points:** cc makes a getppid system call every 16 yield points (tokens, statements) so the kernel can time-slice a long compile.
- **Image (Makefile rule `cc-sysroot.stamp`, only when cc is in PROGS):** /usr/include (libc, libui, libgfx headers; sys/syscall.h rewritten to include <ucos/abi.h>; abi.h at /usr/include/ucos/abi.h), /usr/lib/cc/include (stddef.h stdint.h stdarg.h stdbool.h limits.h float.h stdalign.h stdnoreturn.h iso646.h), /usr/lib (libc.a, libui.a, libgfx.a, crt0_2.o, crt0_3.o). Measured 2026-11-26: 342,655 bytes of files (crt0 objects 67 KB each, mostly the zeroed 64 KiB argument buffer), plus cc 212 KB and ld 57 KB.
- **Predefined macros:** clang's wasm32 set (types, limits, FMT macros used by inttypes.h) plus __wasm__ __wasm32__ __ILP32__, and proposed __ucos__ and __UCOS_CC__. __GNUC__ and __clang__ are not defined. __STDC_VERSION__ 201112L.
- **Unsupported:** _Complex, __int128, _BitInt; inline asm except empty asm(""); .s files; computed goto, &&label; nested functions; constructor/destructor attributes (warned, ignored), alias; long double arithmetic; multidimensional VLAs, pointers to VLA types; VLA/alloca memory freed at function return; _Atomic/_Thread_local accepted with no effect; trigraphs; #line ignored; one unprototyped function called with different argument types in one file; packed bit-fields crossing their container. Most errors stop compilation at the first one.
- **Self-hosting inside UC.OS (2026-11-26, bin/cc/tests/os/selfhost.txt, image with the cc sources at /src/cc):** the clang-built /bin/cc compiles cc (9 files) in 125 ms; that cc2 compiles cc again in 192 ms; cc2 and cc3 are identical (178,869 bytes); cc3 builds ld, which links a working program. Single files: pp.c 72 ms, parse.c 34 ms (Node 26, machine under load 6 to 7).
- **Tests (2026-11-26):** `sh bin/cc/tests/build.sh B && sh bin/cc/tests/run.sh B`: 18 programs compared with clang, 3 mixed-compiler links, 12+ diagnostics, all pass. `fuzz.sh`: 6,750 random expressions, 0 differences. `os.sh`: programs built by cc in the image: libctest 290/290 (also with the libc built by cc), ktest 66/66, sh-tests 238/238 (sh, bc, man, 30 tools by cc). Every program in bin/ compiles and links with cc+ld including Doom. Doom timedemo by cc: same 5026 gametics as clang (2026-11-26). Desktop test with the graphical programs and libc/libui/libgfx all built by cc: 6 screenshots correct (2026-11-26 08:20). Self-hosting under Node: stage 2 == stage 3.

## Log
### 2026-11-26 07:08
Milestones so far: hello world compiled inside UC.OS; libctest built by cc passes 290/290 in UC.OS; ktest 66/66; 31/31 compiler tests vs clang; mixed clang/cc objects link and agree.

### 2026-11-26 07:10
- sh, bc, man and 30 tools built by cc + our ld: sh-tests 238/238, ktest 66/66, libctest 290/290 in UC.OS.
- The libc itself compiled by cc (only lib/mem.s still assembled by clang) + libctest by cc: 290/290 in UC.OS.
- Every program in bin/ compiles and links with cc + ld, Doom included (425 KB). Not yet run in the OS: the graphical ones and Doom.
- Self-hosting under Node: cc built by cc (stage 2) compiles cc again; stage 3 binary is byte-identical to stage 2.
- ld: added --whole-archive (term uses it); signatures are checked only for direct calls (Doom takes addresses of K&R-declared functions, clang and wasm-ld accept that too).

### 2026-11-26 07:40
- First optimisations in (inline small copies, memcpy/memset as bulk-memory instructions, multiply by power of two as shift, rotated loops with inverted tests, no empty continue blocks, no dead trailing return, narrow loads). Compiler suite still 33/33.
- Benchmarks (bench/run.sh): one early run under load 13 only, numbers are noise; with V8 fully optimised, cc's code was close to clang -O2 on 7 kernels; the cold first call was 1.3x to 12x slower. Real measurement pending until the load allows (owner rule: no benchmarks above load 3).
- Image cost of the sysroot: 343 KB of files (headers 52 KB, cc headers 7 KB, libc.a 106 KB, libgfx.a 30 KB, libui.a 13 KB, crt0_2.o and crt0_3.o 67 KB each: clang writes crt0's 64 KiB argument buffer as zeros into the object). Plus cc 212 KB and ld 57 KB.
- cc now makes a cheap system call every 16 yield points (tokens, statements) so a long compile does not freeze UC.OS; effect not measured yet.
- Docs updated in the worktree: ARCHITECTURE.md 13.1, DEVELOPMENT.md, STATUS.md.

### 2026-11-26 08:05
Self-hosting inside UC.OS reached: /bin/cc (clang build) -> cc2 -> cc3, cc2 == cc3 byte for byte (178,869 bytes), timed with a small timeit program compiled inside the OS: whole cc in 125 ms, cc2 rebuilding cc in 192 ms. ld built by cc3 links a working program. New stream design document docs/CC.md (options A/B/C/D, assumptions table, ABI, control flow).

### 2026-11-26 08:20
Desktop test (tools/tests/desktop.mjs, 6 screenshots looked at) passes with init, wm, bar, launcher, term, sh, ls, bc, seq, sort, head, sysbench, htop, fetch and vi built by cc, first against clang's libc/libui/libgfx, then with libc, libui and libgfx also compiled by cc (only lib/mem.s from clang). Tiling, fetch's logo, sysbench, htop, the launcher and the theme switch all look right.

### 2026-11-26 08:35
Doom built by cc runs `-timedemo demo1` (doom1.wad, bin/cc/tests/os/doom.sh): 5026 gametics, the same count as the clang build, so the demo replayed identically (a miscompiled game desynchronises). Timing of one run each under load 5 to 6, not a valid benchmark: clang 242 realtics (727 fps), cc 195 realtics (902 fps).

### 2026-11-26 08:45
Final state of this round. Compiler suite 36/36 (18 programs vs clang, 3 mixed, 15 diagnostics). With the final compiler: ktest 66/66, libctest 290/290, sh-tests 238/238 (programs built by cc), in-OS self-hosting identical again (cc2 == cc3). New: ld --export=__stack_pointer. Speed benchmarks still pending (load never below 3). Handed back to the development stream; everything uncommitted in .worktrees/cc.

### 2026-11-26 10:55 (the development stream)
Re-applied cleanly on `ddff3da` in `.worktrees/cc-on-main` and tested there by the development stream: default suites pass; compiler suite 36 of 36; ktest 109/109, libctest 290/290, sh-tests 238/238 with ktest, libctest, sh, cat, echo, ls, wc, grep, sort built by cc and linked by ld; hello compiled and run inside the OS. Documentation pass by the documents stream. the git stream committed it as `ce13ec9` and opened PR #11. Open: speed of generated code (needs a quiet machine); the fork transform does not accept cc's output yet.
