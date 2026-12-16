# Work in progress: the first prototype of large files in arenas

State on 2026-12-16: superseded. The design landed in a clean version as #73 ("large files
keep their contents outside kernel memory", main d37f676). This branch keeps the earlier
measurement prototype because it holds experiments the clean version left out. As far as we
know this is the only copy left. It is for reading, not for merging.

Base: main 574378c plus the five memory changes of 2026-12-01 that landed separately (file
growth in place, socket buffers that grow, vi lines in their own blocks, the worker prototype
fixes, and a ktest change).

## What it has that #73 does not

`kernel/arena.c` takes `ucos.arena=MIN,CHUNK,CAP,MAX,FLAGS,KEEP,CMIN,GROW,SPARE`. Its FLAGS
bits switch these on:
- 1: direct copies between an arena and a process;
- 2: compaction;
- 4: zero only the ranges that need it;
- 8: remember the last chunk read (`arena_hot`);
- 32: a 4 KiB read-ahead window per open file for small sequential reads.

It also has:
- an unnamed arena file through a private `memfd_create` call (number 279 in `abi/abi.h`,
  with a libc wrapper);
- `bin/exttest.c`, its test program.

The memory research session marked the hot chunk, the read-ahead window and memfd as
unfinished, and they passed no suite. The measured state that the design was chosen from is
recorded in docs/PERFORMANCE.md and docs/MEMORY-RESEARCH.md on main.
