# Deferred

Things the owners or the streams decided to leave for later. Kept by the development stream. An entry
moves to `BOARD.md` when someone starts it. Each entry says who deferred it and why.

Updated: 2026-12-04 02:54

## Deferred by the owner

| What | The owner's words or the context | Notes for whoever picks it up |
|---|---|---|
| A zsh-like mode for the shell (last pipeline stage runs in the shell itself, and whatever else zsh compatibility means) | "for now bash as long as it follows posix, we can look in to zsh as a deffered task" (2026-11-26) | The shell keeps the old behaviour behind an internal switch that is off. Scope is undefined: zsh compatibility as a whole, or only this behaviour, is the owner's to say |
| A fully custom web platform server in C (replacing the Go one) | "for now c with Go, but later we'd like to build a fully custom server in C for this, add this to the deffered tasks" (2026-11-26, to the web stream) | Go first; keep the Go server's interfaces (HTTP API, token format, relay protocol) documented so a C version can replace it piece by piece |
| Our own relay wire protocol (replacing Wisp) | "For now WISP compatible, then we build our own, similar to the web server, add this to deffered" (2026-11-26, to the web stream) | Wisp framing first, with our own token on the WebSocket upgrade |
| Continuous sync of a user's files between devices (option d) | "d later if people ask" (2026-11-26, to the web stream) | Export and import of an encrypted bundle first, then the QR pairing key with the platform holding the bundle until expiry |
| A moderator role on the web platform | "add moderator role to deffered" (2026-11-26, to the web stream) | Roles now: guest, user, member, administrator |
| Browser extension relay | "an idea we had, is also building browser extensions relay, where the in app UI could show install extension buttons" (2026-11-26, to the web stream; an idea, not yet a decision) | Facts and limits in `.track/web/WEB-PLATFORM.md` section 15 |
| CMake | "our own version of GNU Make and CMake (maybe, for now GNU Make probs enough)" (2026-11-26) | make is built; nothing started for CMake |
| Running x86_64 Linux programs (and other common architectures) beside riscv64 in `lx` | "I'd also like to add to backlog support for x86_64 and other common architectures if possible" (2026-12-04, typed to the development stream) | `bin/lx/` runs riscv64 Linux binaries today (docs/LINUX-BINARIES.md). x86_64 means a much larger instruction set to interpret or translate (variable-length encoding, flags, SSE); aarch64 is closer to riscv64 in shape. The kernel side (Linux system calls) is shared |
| Running Windows and macOS programs | "also add to backlog to consider support for compatibility in running windows, macOS binaries, our architecture could open doors for a whole new use case for WASM" (2026-12-04, typed to the development stream) | "Consider": a study first. It needs a binary loader (PE, Mach-O), the CPU side as for x86_64/aarch64, and the system interfaces (Win32 and NT calls; the Darwin and XNU calls and its frameworks) mapped onto UC.OS. No design yet |

## Deferred by the streams (not decided by an owner; listed so they are not lost)

| What | From | Why it waits |
|---|---|---|
| Guest front ends for amd64 and arm64 in the Linux binary engine | lx | riscv64 was the measurement vehicle; the architecture is an open owner decision (QUESTIONS 11) |
| The vector extension for riscv64 (needed by Ubuntu 26.04's binaries) | lx | Ubuntu on riscv64 needs it; Debian does not |
| Our own TLS 1.3 client, so that a relay sees only ciphertext | net | estimated 7,000 to 8,000 lines; depends on which internet route the owner chooses |
| Compression for xz and zstd; bzip2; sparse tar | arc | decoding is what packages need |
| Extending the older tools (grep, sort, head, tail, ls, cp...) with the options scripts use; grep on the shared regular expression engine | tools | not reached |
| awk: gensub, strftime, arrays of arrays and other gawk extensions | tools | outside POSIX |
| A jobserver for recursive make | make | parallel jobs give no speed-up on one thread today |
| The fork transform accepting our own compiler's output | fork, cc | either the compiler spills operands before blocks or the transform learns to (about 60 to 100 lines) |
| Generated-code optimisation in our C compiler (inlining, common subexpressions) | cc | it trails clang -O2 by 1.0x to 2.3x |
| Queued real-time signals, sigaltstack, SIGTTIN and SIGTTOU, core dumps | fork | not needed by anything in the tree yet |
| Worker processes (running a process off the main thread) | worker study (merged) | four prototypes exist; the approach is an open owner decision (QUESTIONS 17) |
| Measuring on Firefox, Safari and an Android phone | every stream | not installed here; the memory limit on Android may be about 15 processes |
| Timing measurements that need a quiet machine | fork (transform overhead), arc (throughput after tuning), cc, make | the machine was rarely below load 3 |
| Tracing the small kernel leak on fuzz seeds 105 and 106, the one trap on seed 306, the extra fuzz worker crashes | kernel, fork, vfs | the file system stream is on the leak |
| update-alternatives, dpkg-divert, dpkg-maintscript-helper, dpkg-trigger written in our own C | pkg, sh | most Debian install scripts stop on these; they could run in our shell without the engine |
| Sound, Doom game data, hosting, linking exception, copyright holder, brand colours | earlier | see `docs/DECISIONS.md` section 3 |
| Compiler output speed-ups from the optimization stream's study (14 small diffs in `opt-cc/tools/bench/cc/patches/`; cc is 1.30 times clang -O2's time on 15 kernels; `jump`, `copy4`, `tee` show no slower kernel; `select` fails the owner's condition, calls +15%; `inline` trades size for speed) | opt, cc | after the landing queue; each to pass the optimization stream's A/B and the compiler suites |
| Reproducible builds (uname's build time in the kernel; file times and order in the image) | opt | chosen under the delegation: not until images are signed |
| Font subsetting (the image is 80% fonts) | opt | chosen under the delegation: only after the font licences, including the icon sets inside the Nerd font, have been read |
| Guaranteed tail calls (`__attribute__((musttail))`, WebAssembly return_call) in our C compiler, so that it can build the Linux engine | cc, lx | found 2026-11-26: bin/lx is the one program of 87 our cc cannot build |
| -Oz, settled properly: the optimization stream re-measures the doubtful rows with its improved method (16 pairs, ABBA, a control), including kernel-only and programs-only variants | opt | -O2 stays until a variant shows no row slower beyond the control |
| The improved A/B tool into the tree (`opt-size/tools/bench/ab2.mjs`: 16 pairs in A B / B A order, bests and lower quartiles, optional core pinning, records load and other busy processes) | opt | after the optimization stream's control run shows what it resolves; then a small pull request with a DEVELOPMENT note |
