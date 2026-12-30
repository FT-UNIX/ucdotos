# Decisions

What the owners decided, what was assumed on their behalf and can be overturned, and
what is still open. Before proposing a change, check it against this file. Do not reopen
a decision unless an owner asks.

How decisions are made here: an agent lays out every option with facts and no
recommendation (unless asked), and an owner chooses. Add each new decision to this file
with its date, the options that were on the table, and who chose.

## 1. Decided by the owners

| # | Date | Decision | Options that were considered |
|---|---|---|---|
| 1 | 2026-11-25 | The project is a real OS that runs in the browser, for the club's showcase on 2026-11-26 and beyond. Time is explicitly not a constraint. | |
| 2 | 2026-11-25 | No web frameworks. | |
| 3 | 2026-11-25 | **Build everything ourselves** ("family D"): a custom kernel, libc, tools and desktop, in C, for maximum control. | A whole-machine emulators (v86, JSLinux, QEMU-wasm), B syscall emulators (CheerpX), C kernels compiled to wasm (unkernel, linux-wasm), D write our own, E simulated web desktops, F streamed real VMs |
| 4 | 2026-11-25 | The kernel is compiled **straight to WebAssembly**; programs are separate wasm modules written for it. Linux binaries are a later goal, not an immediate one. | kernel for a real CPU inside our own emulator; inside v86 |
| 5 | 2026-11-25 | **Process model: hybrid.** One thread with direct wasm-to-wasm system calls and JSPI for blocking by default; CPU-heavy programs may run in their own Worker. | one thread only; one thread plus compiler-inserted loop checks; a Worker per process |
| 6 | 2026-11-25 | **Memory: separate memory per process, copied with a wasm shim** (multi-memory). | one shared memory; separate memories copied through JavaScript |
| 7 | 2026-11-25 | **`fork`: spawn only now, keep fork possible later** through a compile-time stack transform. | spawn only forever; real fork now |
| 8 | 2026-11-25 | **System calls are Linux-shaped** (numbers and semantics), so recompiling Linux programs later means implementing more calls, not redesigning. | our own interface; WASI |
| 9 | 2026-11-25 | **The window manager is an ordinary user program.** The kernel only exposes devices. | window manager inside the kernel; JavaScript draws the screen |
| 10 | 2026-11-25 | **Two themes, switchable**: the deck look (Gruvbox + Fira Code) and the brand look (dark green + JetBrains Mono). The target layout is slide 26 of the club's intro deck. | deck only; brand only |
| 11 | 2026-11-25 | **Text is drawn by our own TrueType rasterizer** in C. | glyph atlas baked at build time; a classic bitmap font |
| 12 | 2026-11-25 | **Programs for the showcase**: shell and core tools, fetch (with a 3D animated logo) and the club pages as files, a vi-like editor, a live system call speed demo, a version of minishell (repo to be provided), Doom, htop, bc. | |
| 13 | 2026-11-25 | **Goal for speed**: system calls faster than unkernel's published figures and as close to native Linux as possible; lean use of WebAssembly. | |
| 14 | 2026-11-25 | Work is split across **parallel Opus subagents** coordinated by one session. | |
| 15 | 2026-11-26 | **Name: UC.OS** ("UC dot OS", UNIX CLUB dot OS). The earlier working name DuxOS is dropped. | EpochOS and a long list of others |
| 16 | 2026-11-26 | **Repository**: https://github.com/42-UNIX-CLUB/ucdotos, branch `main`. The owners run git themselves. | |
| 17 | 2026-11-26 | **Licence: GPL-2.0-or-later.** | GPL-3.0 |
| 18 | 2026-11-26 | **No attribution lines** in commits or pull requests (no `Co-authored-by`, no "Generated with", no `Signed-off-by`), unless an owner asks for one for a specific commit. The git author is the only credit. | |
| 19 | 2026-11-26 | **Build `fork` now** (high priority). This ends the "spawn only for now" part of decision 7. | keep spawn only |
| 20 | 2026-11-26 | **Build persistence now** (high priority): what users write and install survives a reload. What exactly persists and the storage design are still open (section 3). | none; export and import of an archive only |
| 21 | 2026-11-26 | **UC.OS installs Debian and Ubuntu packages** (highest priority): `.deb` files run on this kernel, with a package manager that pulls from Debian or Ubuntu mirrors. The programs inside are run by **translating their machine code to WebAssembly, if that measures faster than interpreting it** (the owner's words: "Option D if this would run better than option C"). This replaces "a later goal" in decision 4. | A boot a real Debian in an existing emulator (third-party code); B our own machine emulator booting Debian's kernel; C our own user-mode interpreter; D translation to WebAssembly; E our own packages in `.deb` format only |
| 22 | 2026-11-26 | **Our own C compiler and our own `make`** (high priority), so software can be built inside UC.OS. CMake maybe later. | porting gcc |
| 23 | 2026-11-26 | **Networking, `git`, `curl` and `wget` are the colleagues' work.** Other work must not duplicate them: programs that need to fetch go through one replaceable layer. | |
| 24 | 2026-11-26 | **Study how UC.OS can reach the internet through the user's browser with no setup by the user** (no installation, script, extension or browser setting), with prototypes that prove the route, for the colleague who builds networking (high priority). The owner: "every option we've been researching requires some form of user installation or script setup, extensions, browser configuration change, all of these would be intrusive to the user experience ... there has to be a way to allow the system to reach the internet through the user browser in some way possible. Currently the problem is only HTTPS requests and especially so with websites with cross origin." Decision 23 stands: the study does not build the network stack or the tools. | |
| 25 | 2026-11-26 | **Research memory management and giving memory back to the browser**, with an agent on it: "research deeper in depth and make sure to have an agent work on finding ways we can optimize and find solutions for memory management and reclaiming". The reclaim policy itself is open (section 3). | |
| 26 | 2026-11-26 | **A service manager that reads a subset of systemd unit files, so Debian services work as shipped.** The owner: "We should have something similar to systemd's init structure if we want to keep this efficient, no? This would also mean a service scheduler structure like systemctl services". | a simpler format of our own; keep today's fixed init |
| 27 | 2026-11-26 | **Add job control to the shell** (Ctrl+Z, background and foreground jobs). The owner: "yes let's add job control." | keep Ctrl+Z off |
| 28 | 2026-11-26 | **SIGPIPE behaves as on Linux**, for pipes and for sockets. The owner: "SIGPIPE replicate Linux" and "On sockets - linux behavior too". | as built (children inherit "ignored" and get a write error) |
| 29 | 2026-11-26 | **Internet access by user tier.** Members authenticated through the 42 intra API (OAuth), or users an admin authorises, get the relay. The intra login only links an account and never creates it, so access survives an intra freeze. Admin users manage accounts, roles, quotas and platform limits, can suspend the relay globally, and are notified of unusual or unsafe behaviour so it can be suspended automatically in an emergency. Everyone else can connect their own relay, and keeps whatever needs no relay. Regular authenticated users (not unauthenticated ones) may get a rate-limited proxy to high-trust hosts on a whitelist (package mirrors, GitHub for `git clone`), with apt signature checks. The owner's words, in full: "for authenticated members (42 intra auth'd or specifically authorized users by admins), let's include it as 42 intra api oauth authenticated users, let's create a fork session to work on the web part around this since this will include user roles for admin users of the platform to manage crud behavior and user quotas and platform limitations as well as global panic toggles as well as the intra auth should only be an account link rather than account created, to guarantee user account access when for example a 42 student is on freeze which doesn't allow them to access applications utilizing intra api, as well as notifying possibly configured admin users for unusual behavior or possible unsafe states to auto safety suspend the relay globally on emergencies. For all other non 42 or non platform authorized users, they should also be able to connect their own relay. As well as whatever is accessible without a relay. For mirrors and github repo with git clone or whatever is high trust, on regular authenticated users (not unauthenticated users), we can serve a rate limited proxy probably on a list of whitelist relays. Including package signature checks for apt probably. My colleague will be submitting a PR with what he has and we will work out the details regarding wiring everything together and fully optimizing and fleshing out problems." | browser fetch only; a narrow proxy for everyone; a full relay for everyone |
| 30 | 2026-11-26 | **File system: permission bits are enforced, and a root user exists**; what persists stays as designed; **a second tab cannot open UC.OS while one is already running**. The owner: "perm bits are enforced, root user exists (perhaps for authenticated admin users or even authenticated 42 or specifically authorized users by admins), what persists looks fine, for second tabs, I believe if a user has an instance of UC.OS open they shouldn't be able to open in a second tab until the one already running is closed". Who becomes root is not settled ("perhaps"). | store bits only; no users; a read-only or separate second tab |
| 31 | 2026-11-26 | **Browser storage is shown like disk usage, with an alert when it gets close to the limit.** The owner asked "I believe we can display browser storage almost like how disk usage is displayed? Is this possible? once browser storage gets close to limit display an alert notification?" and, told it was possible, had it built. How it looks and the threshold are assumptions (section 2 of the work that builds it). | |
| 32 | 2026-11-26 | **Shell: the last stage of a pipeline runs as bash does, as long as it follows POSIX** (in a subshell); a zsh-like behaviour is a deferred task. **`.` searches as POSIX says** (PATH only). The owner: "for now bash as long as it follows posix, we can look in to zsh as a deffered task, create a deffered task list" and "follow posix". | last stage in the shell itself (ksh, zsh); `.` also searching the current directory |
| 33 | 2026-11-26 | **The club's Virtual Clubroom is UC.OS's identity provider**: accounts, sign-in and the link to a 42 intra account live there (decision 29: the intra login links an account and never creates it). The Clubroom creates accounts at the first 42 login today; the owner: "There will be an update for vclubroom that adds the missing account linkage requirement so it should be fine, let's design around that". Its identity-provider feature (OAuth applications with PKCE) is decided in the Clubroom's own records but not built yet. | reuse the Clubroom's 42 OAuth parts in a separate UC.OS platform; two separate systems |
| 35 | 2026-11-26 | **The web platform (accounts and the relay)**, answered point by point at 12:53. Roles are split: identity, account status and the 42 link stay in the Clubroom; member grants, UC.OS administrators, quotas and relay bans live in UC.OS's platform. Sign-in is backend for frontend (the platform holds the tokens; the page has a session cookie; relay tokens are short-lived), with a test OpenID Connect stand-in until the Clubroom's provider exists. The platform has its own repository in the club's organisation, runs on one VPS behind one origin, and is written "for now c with Go, but later we'd like to build a fully custom server in C for this" (so rule 3, everything custom, does not bind the platform for now). Any 42 campus; one 42 account per platform account; the member role expires each school year. "The admins are the maintainers", bootstrapped by 42 login. Relay quotas: "make it half on all 3 params for now and tune over time" (2.5 GB a day, 8 connections, 15 new destinations a minute, ports 80 and 443). The relay protocol is Wisp-compatible for now, our own later. Automatic global suspension with e-mail and chat notices; an own relay address kept in the browser with optional sync; root for everyone in their own copy; data kept minimal, logs 30 days. Deferred by the owner: a server in C, an own relay protocol, a moderator role. The full table is in the platform's design notes. | the options in each row of that table |
| 36 | 2026-11-26 | **The open questions are delegated.** After being given the options for every open question at 13:33, the owner: "do whichever and however you believe best as long as everything lands and no problems emerge or performance or optimizations don't get worse". On who pushes to the colleagues' branches, just before: "we push". The choices made under this delegation are in section 2, each marked as such and reversible; they are not the owner's own decisions. The delegation covers the questions open at that moment: new product, naming or design questions still go to an owner. | answer each question one by one |

Notes that go with these:

- On 4: an owner first asked for a layer "better than WebAssembly". That is not possible
  in a browser: only JavaScript and WebAssembly execute there, so any layer we add sits
  on top of wasm and is slower. The decision was then to use wasm directly and well.
  "C with inline assembly" means WebAssembly instructions here, not x86 (see
  ARCHITECTURE.md section 13).
- On 5: only the one-thread half is built. See STATUS.md.
- On 8, the three rungs of Linux compatibility that were explained: (1) our own programs,
  which is where we are; (2) Linux programs recompiled from source against our libc, which
  needs more system calls; (3) unmodified Linux binaries, which needs a CPU emulator with
  a JIT plus most of Linux's roughly 350 calls and brings back emulation cost.
- On 17, what was explained before the choice: GPL-2.0-or-later lets us take code from
  GPL-2.0-only projects (Linux, BusyBox) and from GPL-3.0 projects; GPL-3.0 would have
  given an explicit patent grant and anti-lockdown terms but excluded GPL-2.0-only code.
  Serving the site counts as distributing binaries, so the source must be offered (the
  login message names the repo).

## 2. Assumptions made by agents (reversible; an owner can overturn any of them)

| Assumption | Why | How to reverse |
|---|---|---|
| "Linux-shaped" means Linux's **generic** call table (the one aarch64 and riscv use), not x86-64's. | It is what a new Linux architecture gets. | One header: `abi/abi.h`. |
| The kernel runs on the page's **main thread**. | Direct canvas access, simplest. | Move `boot()` into a Worker with an OffscreenCanvas. |
| The window manager's modifier key is **Alt**. | Browsers and host systems take the Super key. | `set mod` in `~/.config/wm/config`. |
| Tiling layout is **master and stack**, 4 workspaces, 12 px gaps, radius 8. | To match slide 26. | The same config file. |
| The first terminal runs `sh /etc/welcome` (fetch, then a shell). | So the desktop greets with fetch like the slide and stays open. | The `exec` line at the end of the wm config. |
| Time slice is **8 ms**, with the clock read on every 256th system call. | Keeps input and a 60 Hz screen alive. Reading the clock costs about 400 ns in Chrome; at every 64th call it doubled the cost of the cheapest calls. The price: a process making slow calls (0.1 ms each) is only checked every 25 ms or so. | `SLICE_MS` in `kernel/kernel.h`; the mask in `syscall_pid`. |
| Limits: 64 processes, 64 descriptors, 16 ptys, 24 window clients. | Simple fixed tables. | See ARCHITECTURE.md section 14. |
| In the `brand` theme, blue, purple and aqua (and their bright versions) are **placeholders**. | The club's brand defines only 7 colours; a terminal needs 16. | `rootfs/usr/share/themes/brand.theme`. |
| Default theme is `deck`. | The deck is what the showcase audience has seen. | `rootfs/home/user/.config/ucos/theme`. |
| Doom: A/D **turn** (like the arrows); the game's memory zone is 16 MiB; no sound. | Stated in the port's brief. | `bin/doom/doomgeneric_ucos.c`, `i_system.c`. |
| Source files carry SPDX tags and **no copyright holder line**. | Whose name goes there is the owners' call. | Add a line to the headers and README. |
| `.gitignore` excludes build output and `bin/doom/wads/`. | Game data licence is undecided. | Edit `.gitignore`. |
| The club's source documents (guidelines, PDF, PowerPoint, `unix-club-logo/`) are **not in git**. | They contain phone numbers and e-mail addresses. | An owner can add redacted versions. |
| OS identity strings: `uname` reports `UC.OS`, release `0.1.0`, machine `wasm32`, host name `42lisboa`, user `user`. | Needed something. | `kernel/kernel.h`, `kernel/syscall.c`, `bin/init.c`. |

## 3. Open: an owner needs to choose

| Topic | Options | Blocks |
|---|---|---|
| **Web platform: what is still open** | carrying a user's UC.OS data to another device: a QR code holding the data; a QR code as a pairing key with the data through the platform; an encrypted file export; continuous sync for signed-in users. Assumed until the owner says otherwise: relay tokens signed with Ed25519 | |
| **Doom A/D keys** | turn (now) or strafe | |
| **Hosting** for dux.ensui.dev and the colleagues' subdomains | Any static host works (`make dist`). Each domain could be an independent copy, redirect to one canonical domain, or show a different machine. No special headers are needed today. | Going live |
| **Persistence: what remains open** | Decided: build it (20), keep what persists as designed, one tab at a time, show storage use with a warning (30, 31). Open: which users become root; IndexedDB or the Origin Private File System, and the details of the overlay, as the work that builds it proposes | |
| **Automatic memory reclaim policy** | Candidates are being simulated. The owner said "a combination could be the best", and wants short-lived programs such as a compiler run exempt. Not decided | |
| **Networking** | none (now); HTTP only through `fetch`; outbound TCP through a relay server someone runs | |
| **Worker half of the hybrid model** | when, and which programs run there | Freeze-proofing against pure CPU loops |
| **Sound** | a kernel audio device feeding Web Audio | Doom sound |
| **minishell** | the owner will provide the repo; it must be adapted from `fork`+`execve` to `spawn` | |
| **Linking exception** | Every program links our GPL libc statically, so third-party programs must be GPL-compatible unless the libc (and libgfx, libui) get a linking exception. | Non-GPL programs for UC.OS |
| **Copyright holder** | the three authors, or the club | Licence headers |
| **Brand theme colours** | approve or replace the placeholder blue, purple and aqua | |
| **The 42 glyphs in public** | The club's own brief says to clear public use of the 42 logo with the campus. The mark (which contains the 42 glyphs) is drawn by fetch and the wallpaper. | Public launch |
| **Browser floor** | JSPI needs Chrome/Edge 137+, Firefox 153+, Safari 27+. Accept, or add a fallback (a compile-time stack transform) for older browsers. | |

## 4. Background: the research that led here

Before any code, the options for "an OS in a browser" were surveyed (six families, about
25 engines). The points that shaped the decisions:

- unkernel (a Linux kernel compiled to wasm that emulates aarch64 user programs) showed
  that a wasm-native kernel makes system calls nearly free compared with emulating a
  whole PC: it publishes 172 ns for `getppid` against 1,662 ns under qemu-system.
- The catch in that family is user programs: wasm has no MMU, so either every program is
  rebuilt for wasm (no real `fork`) or the user CPU is emulated (slow user code). UC.OS
  takes the first answer.
- A browser cannot open raw network sockets, so any networking needs a relay server.
- Browser storage is per origin: files saved on one domain do not exist on another.
