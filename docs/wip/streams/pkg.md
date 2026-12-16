# pkg: dpkg and apt equivalents: read, install, remove .deb packages; resolve from Debian and Ubuntu indices

- **Branch / worktree:** `feat/package-manager` in `.worktrees/pkg`
- **Owner:** agent finished 2026-11-26 07:00; not yet verified by the development stream
- **State:** ready for review
- **Updated:** 2026-11-26 07:05
- **Next step:** the development stream re-runs the native suite (272) and the in-OS test (37), then swaps the stand-in for the real libarc
- **Waiting on:** arc (real library), vfs (links, modes, long names)

## Done so far
- agent reports: native suite 272 of 272; in-OS 37 of 37; version fuzz 0 disagreements with a Python oracle
- real Debian trixie hello and coreutils installed into a scratch root (18 packages), files verify
- solver checked on 54 real resolutions by an independent checker
- Debian main index: 28 MB arena, loads in 0.5 to 1.1 s inside UC.OS, solver 16 to 37 ms

## Needs from others
- kernel/vfs: file names are limited to 63 bytes; apt's index names for Ubuntu and for Debian updates and security are 67 to 84 bytes, so `apt update` from those fails
- kernel/vfs: utimensat with explicit times sets "now"; symlinks, hard links, modes, fsync missing
- arc: `libarc/arc_standin.c` must be deleted when the real library lands; md5 and sha512 struct layouts are guesses
- a stray directory with a garbage name and `libpkg/tests/__pycache__/` in the worktree must not be committed (the owner may remove them)

## Assumptions and questions for the owners
- QUESTIONS 11, 12, 13; default sources; what to do with packages whose scripts cannot run; program names
- writing update-alternatives, dpkg-divert, dpkg-maintscript-helper, dpkg-trigger in C would let most maintainer scripts run in our own shell

## Log
### 2026-11-26 07:05
Tracking file created by the development stream from the agent's final report.
