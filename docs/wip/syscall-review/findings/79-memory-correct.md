# PR #79 memory, correctness reviewer (rev/memory 5a32e4b), 2026-12-04. Reproducer sysrev-work/mem-a/bin/mmrev.c, log mem-a/mmrev.log; RSS script scratch/rd.mjs
No kernel memory-safety bug. Merged tree has no mmap/munmap/mprotect/brk (ENOSYS): whole memory is one anonymous mapping.
1. MEDIUM measured: MADV_DONTNEED zero-fills via shim, committing untouched pages (kernel/mm.c:77, zero_range :33): 128 MiB untouched -> 183 MiB RSS plain vs 55 MiB compare-then-zero. Disclosed 10.1; fix: compare then write (shim export).
2. MED-LOW proved: 64 KiB pages: madvise(p,4096,DONTNEED) on 64K-aligned p zeroes 64 KiB silently (EINVAL 15/16 otherwise). Docs list only EINVAL. Document or decide D3.
3. LOW proved: DONTNEED ignores mlock (Linux EINVAL); MS_INVALIDATE on locked range 0 (Linux EBUSY). lock_range :118 records nothing.
4. LOW proved: address 0 counts as mapped (mapped/mapped_prefix :20-28): madvise/mincore/mlock/msync at 0 return 0, DONTNEED EFAULT; Linux ENOMEM. memory.md 10.11 wrong. Fix: [0,64K) hole.
5. LOW proved: DONTNEED over .data gives zeros (Linux restores file values); process died. Document or refuse below __heap_base.
6. LOW read: kfuzz mm mode mincore vector can overrun scratch (bin/kfuzz.c:482) into worker globals.
7. nits: mincore wrap at exactly 4 GiB; check order ENOMEM before EFAULT; DONTFORK no-op (disclosed); docs/syscalls/memory-state.md:91 has a personal local path (a home directory path) and a handover note: remove.
Fine: madvise arg order, refused advices incl WIPEONFORK, FREE no-op, MADV values; mincore bounds; msync flags (no file mappings, no i->data, no arena issue); mlock flags (RLIMIT_MEMLOCK not enforced, disclosed); membarrier QUERY truthful; numbers; libc wrappers; migrate.c comment-only.
