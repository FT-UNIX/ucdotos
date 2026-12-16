# Work in progress: how deep each program's stack really goes

State on 2026-12-16: a finished measurement, kept for the open question of the default stack
size (docs/MEMORY-RESEARCH.md lists it as open). Nothing here changes the system.

Every program is linked with a 1 MiB stack, and that stack is most of a small program's
starting memory (`/bin/true` starts with 1,088 KiB, of which 1,024 KiB is stack). A smaller
stack makes process starts cheaper, so we needed to know how much stack each program uses.

## How it was measured (2026-11-29)

A measurement hook in `boot/host.mjs`, never meant for main, is kept here as
`stack-depth/host-stackmark.diff`. When a process ends, the hook scans its stack from the
bottom for the first non-zero word and records the deepest byte written, keyed by the
program's module. It is turned on by `UCOS_STACKMARK=<file>` under Node.

The pass ran on the tree of `kernel: the copy shim checks the range itself` (landed as #52).
It covered the Node suites, the desktop and component screenshot suites, Doom, busybox under
lx, the make cases (32 of 32) and the package tools (49 of 49). In all, 121 programs started.
15 never started: chgrp, chown, fbdemo, fsbench, hostname, ifconfig, kbench, kill, ln,
netstat, ping, progbench, tcpdump, test, ubench.

## Results

The full table is `stack-depth/table.txt`, and the raw marks are `stack-depth/marks.txt`.

| Program | Deepest stack used |
|---|---|
| kfuzz | the whole 1 MiB (it recurses on purpose) |
| sh | 509 KiB (about 5 KiB per level of shell function recursion, so 256 KiB would end a script at about 50 levels; 1 MiB allows about 200) |
| lx | 144 KiB, with or without a guest |
| apt, dpkg, nettest, persisttest, install, apt-keyring | 65 to 77 KiB |
| everything else | under 29 KiB |

The optimization stream timed process starts at three stack sizes the same day, in Chromium, at 16 rounds,
on a loaded machine. Compared with 1 MiB:
- a program that only starts and waits ran faster at both 256 KiB and 64 KiB;
- starting `sh` was slower at both sizes (best-of-rounds figures 1.105 and 1.222 times as
  long).

The options (one size for all, a size per program, or a stack that grows) are for the owners.
