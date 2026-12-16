# doom: Doom playable in the hosted build (game data fetched on first use, own files dropped in)

- **Branch / worktree:** detached at 980c1d3 in `.worktrees/doom` (no git writes; the git session takes the working tree)
- **Owner:** doom agent started by the development stream
- **State:** ready for review (nothing committed; working tree of .worktrees/doom)
- **Updated:** 2026-11-26 12:36
- **Next step:** owner confirms the placeholders below; timings on a quiet machine; then the git stream
- **Waiting on:** nothing

## Done so far
- Remote files fetched on first open (kernel/remote.c, SHA-256 in C), host block, Node reader:
  ktest 124/124 (15 new), libctest 290/290, sh-tests 238/238 (`make test`, 12:04).
- Doom: progress bar while the data arrives, errors shown in its window, ~/Downloads searched
  first, stat-based IWAD search so only the chosen file is fetched.
- Build: tools/remote-files.sh (B/files + /etc/remote-files, .gz, Freedoom licence, Freedoom
  launcher entry), `make WADS=`, `make dist` copies files/; tools/get-doom-data.sh verified once.
- Page: drop and Ctrl+Alt+O into /home/user/Downloads, status box.
- Node: Doom title, play (save FOUND), demos (no problems), timedemo (doom1 5026 tics,
  freedoom 7117), window (exits) with BOTH files arriving as remote files; launcher test
  both files; offline message; no-data message then import.
- Chromium 158 (tools/browser.mjs): cold, throttled, offline, Freedoom, import (chooser via
  Ctrl+Alt+O + synthetic drop): all checks ok; no data request before Doom starts.

## Measurements (timings PENDING: load was 3.0 to 4.7 during every run, no quiet lock taken)
| What | doom1.wad | freedoom1.wad |
|---|---|---|
| bytes on the wire, Chromium (encodedDataLength of files/NAME.gz) | 1,756,483 | 10,280,136 |
| kernel wasm memory, desktop, before -> after the data arrived (Chromium and Node) | 16.4 -> 21.5 MiB (Node 17.4 -> 21.5) | 16.4 -> 44.9 MiB (Node 17.4 -> 44.9) |
| kernel memory, Doom alone as init (Node) | 17.5 MiB | 40.9 MiB |
| Doom process memory (-stats) | 347 pages = 21.7 MiB | 347 pages = 21.7 MiB |
| JS heap while the data arrived (Chromium, Runtime.getHeapUsage) | 0.9 -> at most 1.1 MiB (throttled: 2.8) | 0.9 -> at most 1.0 MiB |
| first start, Enter in launcher -> title, localhost, indicative only | about 0.16 to 0.3 s | about 0.6 s |
| same at 400 kB/s (DevTools throttle) | 4.5 s (data 2.9 s) | not run |
| second start (file in memory) -> I_InitGraphics line | under 30 ms (first poll) | under 30 ms |
Bytes are not held twice: the host writes 16 to 64 KiB chunks into the kernel buffer and the
JavaScript heap never grows by the file size (table). The kernel's growth equals the file size.
"Warm browser cache" was not measured: tools/browser.mjs serves with no-store; "warm" above
means the second start in the same session.

## Needs from others
- **the web stream (through the development stream).** Nothing leaves the browser: a dropped or picked file
  goes from the user's disk into kernel memory and nowhere else. The page-side interface,
  for a platform page that wants to hook in or restrict it:
  - Events on the page (`boot/page.mjs`, block "files from the user's disk"): `dragover`
    and `drop` on `window`; `keydown` Ctrl+Alt+O on the canvas opens a hidden
    `<input type=file multiple>` (the key press is the user gesture; no program inside the
    OS can open it). Status text appears in `<div id="note">`.
  - Call: `ucos.importFile(path, blob)` (from `boot/host.mjs`), resolves 0 or a negative
    errno (-28 ENOSPC: over the limit or out of kernel memory; -23 ENFILE: 32 transfers
    busy; -22 EINVAL: bad name; -5 EIO: the bytes did not arrive or the name is a
    directory). The page writes to `/home/user/Downloads/NAME`.
  - Limits: 256 MiB per file (`IMPORT_MAX` in kernel/remote.c, same figure in page.mjs);
    the real limit is kernel memory (32-bit wasm, at most 4 GiB in all, and memory never
    shrinks). A second file with the same name replaces the first.
  - To restrict or disable it, a platform page would remove or wrap the three listeners
    and the `importFile` call; nothing in the kernel depends on them.
  - Remote files: fetched from URLs relative to the page (`files/NAME`, `files/NAME.gz`),
    same origin, no credentials, SHA-256 checked in the kernel on every fetch. If they
    are ever served from another origin (a CDN): that origin must send
    `Access-Control-Allow-Origin` for the page's origin, and must be in `connect-src`.

## Documentation notes
For the documents stream. All of this is in the working tree of `.worktrees/doom`, not on main yet.

- **DECISIONS.md, new rows (owner, 2026-11-26), in the owner's words:** "push the Doom
  task prio up the list to HIGH for now since is a quick win for a demo". Which data:
  "Shareware default, freedoom selectable, and option for user supplying if necessary
  for the web interface message the the web stream session". How it reaches the browser:
  "Fetched when Doom starts" (chosen over putting it in the boot image, and over a
  background download after boot). The open item "Doom game data" closes with these.
  The `.gitignore` row stays (bin/doom/wads/ is still ignored; the build serves the files
  beside the image, they never enter git or initrd.tar). Assumed rows: everything in
  "Assumptions and questions" above, marked as placeholders until confirmed.
- **STATUS.md:** known problem "Doom has no game data in the image" goes away: the image
  lists /usr/share/games/doom/doom1.wad and freedoom1.wad (when bin/doom/wads/ had them at
  build time); the first open downloads them. The Doom row: "plays from the launcher with
  the shareware data fetched on first use (progress bar), Freedoom from its own launcher
  entry or `doom -iwad freedoom1.wad`, or a file of the user's own dropped onto the page;
  with no data built in, Doom says so in its window". "Doom has no sound" stays. New row:
  files from the user's disk (drop, Ctrl+Alt+O) into ~/Downloads.
- **ARCHITECTURE.md:**
  - section 2 (host): new import `fetch(id, url, url_len, dst, size, gz)`; new kernel
    exports `remote_data(id, len)`, `remote_end(id, ok)`, `remote_buf(id)`,
    `remote_scratch()`, `import_begin(len, size)`; `boot()` option `remote(url)` (a
    Promise of a fetch Response; the page passes fetch relative to its folder, the Node
    tools pass tools/remote-node.mjs); returned object gains `importFile(path, blob)`.
    The host is called once per fetched file and writes chunks straight into the kernel
    buffer (no whole-file copy in JavaScript); it never calls the kernel from inside the
    import (queueMicrotask).
  - section 7 (files): remote files (kernel/remote.c): manifest /etc/remote-files
    (`PATH SIZE SHA256 URL [gz]`), read at boot after the initrd; a remote file has its
    real size and st_blocks 0 until fetched; first open fetches (blocking path; other
    openers join the same wait; O_NONBLOCK gives EAGAIN and starts it; st_blocks shows
    progress); SHA-256 checked in the kernel as bytes arrive; failure: EIO once to each
    waiter, file unchanged, next open fetches again; O_TRUNC for writing skips the fetch;
    once fetched it is an ordinary owned file. Up to 32 records (NREMOTE) shared by
    manifest entries and imports in progress. Known gap: a pid that dies while waiting
    leaves a bit, so the next process with that pid gets one spurious EIO from that file.
    Uses `inode->priv` for regular files (it was only used by sockets).
  - section 10 (page): drop and Ctrl+Alt+O; files go to /home/user/Downloads; 256 MiB
    limit; the `#note` status box.
  - section 14 (limits): remote/import records 32; import 256 MiB.
- **DEVELOPMENT.md:** `make` runs tools/remote-files.sh on every build: B/files/ (data,
  .gz, licence, test files) and B/root/etc/remote-files; `make WADS=DIR` takes the WADs
  from DIR (default bin/doom/wads); `make dist` copies B/files to dist/files.
  tools/get-doom-data.sh [DIR] downloads and checks both data files. run.mjs and
  shot.mjs read remote files from the build directory (tools/remote-node.mjs) and take
  `--remote-rate=BYTES_PER_SECOND` and `--remote-off`; test hooks in URLs: `.once.`,
  `.flaky.`, `.slow.`. browser.mjs gains `t.requests`, `t.send`, `t.on`. ktest count
  becomes 124 (15 remote checks). Doom tests: mkimage.sh no longer copies the WAD into the
  image (data arrives as a remote file; freedoom1.wad adds `-iwad`; `none` = no data);
  new bin/doom/tests/launcher.mjs, message.mjs, import.mjs, browser.mjs.
- **Manual pages** (not touched): doom(6) or similar could mention `-iwad
  freedoom1.wad`, ~/Downloads and the progress bar; a page about dropping files.

## Assumptions and questions for the owners
Every name below is a placeholder for the owner to confirm. Each was a mechanical choice
inside the decided design ("fetched when Doom starts"; shareware default, Freedoom
selectable, user's own file); how to reverse it is given.

1. **Mechanism: a lazy file in the VFS (built).** Alternatives considered:
   - (a) lazy file (built): any program opens the path as usual; `ls`/`stat` show the
     real size from boot (st_blocks 0 until it arrives); kernel cost: kernel/remote.c
     (about 300 lines with SHA-256), 4 lines in syscall.c, 2 in main.c; host: one import
     and three kernel exports. Works for every program, not only Doom.
   - (b) a device such as /dev/hostfetch that a program writes a URL to and reads bytes
     from: no VFS change, but every program must know about it, a copy of the file is
     made by the program (process memory) and again if it wants it as a file; progress
     and concurrency are each program's problem.
   - (c) the program asks the host directly (a new import into programs): breaks the
     rule that a program talks only to the kernel; no JavaScript-free data path into
     the program's memory exists without the kernel's shim; would need a new syscall
     anyway. Rejected for those reasons.
2. **Hash: SHA-256 written in C in the kernel (kernel/remote.c), checked on every fetch.**
   Nothing on main had one. Alternatives: (a) crypto.subtle in the host (allowed by the
   web session): needs the whole file in one buffer, so the bytes would be held twice
   at the end of each fetch (a copy in JavaScript plus the kernel's), and Node needs
   node:crypto as a second path; (b) none: refused by the web session's constraint 2.
   The C version hashes each chunk as it lands in kernel memory: no second copy, the
   same code under Node and in the browser, and it is covered by ktest (wrong hash
   test). Cost: about 1 KB of kernel code; speed not measured separately (the 28.8 MB
   Freedoom file arrives in about 1 s under Node including the hash). Reverse: replace
   sha_* with a host call.
3. **Errno for a failed fetch: EIO**, for offline, HTTP error, wrong size and wrong hash
   alike, given once to each process that was waiting for that fetch; the next open
   fetches again. Why: a program already understands EIO as "the storage failed, try
   later"; the kernel console says which failure it was. Alternatives: ENOENT for 404
   (misleading: the file is listed), ENETUNREACH for offline (Linux uses it for sockets,
   not files), EBADMSG for a wrong hash.
4. **Fetch on open, not on read**; O_NONBLOCK open starts the fetch and returns EAGAIN
   until done (how Doom shows progress); st_blocks shows bytes received / 512. Opening
   with O_TRUNC for writing does not fetch (the old contents do not matter). Executing a
   remote program before it was fetched gives ENOEXEC (proc.c untouched).
5. **Directory and manifest names:** data beside the image in `files/` (dist/files/
   doom1.wad, .gz, freedoom1.wad, .gz, freedoom-COPYING.txt, test/); manifest
   `/etc/remote-files`, lines `PATH SIZE SHA256 URL [gz]`. In the OS the data shows as
   `/usr/share/games/doom/doom1.wad` and `freedoom1.wad` (where the engine already looks).
6. **gzip:** built when it makes the file smaller (doom1.wad 4,196,020 -> 1,756,050 bytes;
   freedoom1.wad 28,795,076 -> 10,278,537), manifest flag `gz`; the host tries NAME.gz
   first, unpacks with DecompressionStream, falls back to NAME. A static host that already
   compresses on the wire (Content-Encoding: gzip for the .gz, or for the plain file):
   the browser hands over decoded bytes; the host looks at the first two bytes and only
   unpacks real gzip, so both cases work. Not tested against such a server (the test
   servers send no Content-Encoding).
7. **Choosing the data:** built the two cheapest that need no new program: (a) a
   second launcher entry "Freedoom" (`exec=doom -iwad freedoom1.wad`, written by the
   build only when freedoom1.wad is present) and (b) `doom -iwad freedoom1.wad` from a
   terminal (the engine's own option). Not built: a chooser before the game, a
   `DOOMWAD`-like variable, a config file under ~.
8. **User's own file:** goes to `/home/user/Downloads/NAME` (directory created on first
   use). Second file with the same name replaces the first (as cp). Limit 256 MiB.
   Doom searches ~/Downloads FIRST, so a dropped doom.wad or doom2.wad is what a plain
   "Doom" plays (one line in d_iwad.c; reverse by moving it after
   /usr/share/games/doom). A file whose name is not one the engine knows (for example
   "mydoom.wad") must be named with `doom -iwad ~/Downloads/mydoom.wad`; not tested.
9. **No-drag way: the page's own key chord Ctrl+Alt+O** opens the browser's file
   picker (the key press is the gesture). Free in the wm config today. On some
   keyboard layouts Ctrl+Alt acts as AltGr; not checked. Not built: an `upload` command
   inside the OS; per the web session's constraint 5 it would have to end in a page
   element the user clicks (the OS would ask the page through a new host call to show a
   button), which is more code than the chord.
10. **Feedback for a drop:** a small text box at the bottom of the page (`#note`,
    deck colours) for 5 s. This is the first DOM element over the canvas besides the
    boot log. Alternative: a message drawn by the OS (no notification system exists).
11. **Doom shows its fatal errors in its window** when stderr is not a terminal (started
    from the launcher) or the window is already open; a key, a click, closing or 60 s
    dismisses it; `-nogui` turns it off.
12. **Freedoom licence:** freedoom-COPYING.txt is copied beside the file in `files/` and
    into the image as /usr/share/games/doom/freedoom-COPYING.txt; the engine's warning
    for Freedoom is unchanged. The shareware file carries no licence file today; Debian's
    copyright file for it (John Carmack's "freely distributable" e-mail and id's
    licence text) could be served beside it the same way: owner's choice.
13. **doom1.wad source:** id Software no longer hosts it; tools/get-doom-data.sh takes
    it from Debian's archive (package doom-wad-shareware 1.9.fixed-5, non-free), which
    ships the file unmodified: SHA-256 1d7d43be...c771, MD5 f0cefca4...1abe (the 1.9
    shareware file). The ibiblio/Slitaz URL that Gentoo's ebuild uses answered 404 on
    2026-11-26. Freedoom from the project's GitHub release v0.13.0.
14. Observed for the owner, not changed: Doom opens as an ordinary tiled window (half the
    screen beside the terminal, picture at 1x); Alt+f makes it full screen. Options: keep;
    open Doom full screen (UI_FULLSCREEN role in DG_Init, one line); a launcher entry
    `doom` that asks the wm for fullscreen. A/D still turn (open decision, untouched).

## Log
### 2026-11-26 11:44
Started. Load 4.5. No SHA-256 exists anywhere in the tree on 980c1d3 (grep over the
worktree). Web session constraints received through the development stream (same origin, hash checked on
every fetch, host only, import stays in the browser, picker only from a real gesture).

### 2026-11-26 12:06
Built and first runs. ktest 124 checks 0 failed (109 + 15 remote), libctest 290, sh 238.
Doom title from data fetched through the mechanism under Node (doom1.wad.gz, 0.2 s).
Launcher test on the desktop with --remote-rate=600000: progress bar visible, one
request, second start fetches nothing, kill returns to the desktop. Offline: message in
the window, a key closes it. No-data image: message, then an imported doom1.wad in
~/Downloads plays. tools/get-doom-data.sh verified once into build-doom/dl (both sums
match). Twice today I started a run while $UC_ROOT/.track/bench.lock existed
(11:56, an opt-engines measurement): my runs were the Doom launcher test and a 20 s
build. Since then every heavy step goes through build-doom/gate.sh (load below 5 and
no lock). The opt-engines agent's numbers between 11:54 and 12:06 may be disturbed by me.

### 2026-11-26 12:36
Verification batch 12:02 to 12:20 (gated): suites green, desktop screenshots unchanged
except the launcher list now shows "Freedoom" (images built with freedoom1.wad); a
desktop run with full log shows 0 fetches. All Doom tests pass with both files arriving as
remote files. Chromium runs 12:20 to 12:35: all checks ok. One test bug found and fixed:
screenshots in bin/doom/tests/browser.mjs were not awaited, so some were taken after the
next keys (Doom looked gone); a step-by-step run and a re-run show it was the test only.
Left behind in .worktrees/doom (all git-ignored build dirs): build-doom/ (image, dist with
44 MB of data, shots, dl/ with the two downloaded WADs, t/ Chromium profiles, gate.sh,
run-tests.sh, run-browser.sh, dbg.mjs, mem.mjs, logs, a stale remote.stamp),
build-doom-nodata/.
