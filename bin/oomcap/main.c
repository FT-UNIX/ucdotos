// SPDX-License-Identifier: GPL-2.0-or-later
/* oomtest: what happens when a process cannot get more memory (study only, not for main).
 *   oomtest grow     malloc 64 MiB blocks, never written, until NULL; then smaller ones
 *   oomtest abort    then call abort(), as libjs does on a failed allocation
 *   oomtest touch N  malloc and write N MiB, then exit 0 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
int main(int argc, char **argv) {
  const char *mode = argc > 1 ? argv[1] : "grow";
  if (!strcmp(mode, "touch")) {
    int n = argc > 2 ? atoi(argv[2]) : 16;
    for (int i = 0; i < n; i++) { char *p = malloc(1 << 20); if (!p) { printf("NULL at %d MiB errno %d\n", i, errno); return 1; } memset(p, 1, 1 << 20); }
    printf("touched %d MiB, memory.size %u pages\n", n, (unsigned)__builtin_wasm_memory_size(0));
    return 0;
  }
  unsigned long long total = 0; int blocks = 0;
  printf("start: memory.size %u pages\n", (unsigned)__builtin_wasm_memory_size(0));
  for (size_t sz = 64u << 20; sz >= 16; sz >>= 2) {
    for (;;) {
      errno = 0;
      void *p = malloc(sz);
      if (!p) { printf("malloc(%u) = NULL after %d blocks, errno %d (%s), memory.size %u pages, last block held %llu bytes in all\n", (unsigned)sz, blocks, errno, strerror(errno), (unsigned)__builtin_wasm_memory_size(0), total); break; }
      *(volatile char *)p = 1;   /* one byte, so the block is real */
      total += sz; blocks++;
      if (__builtin_wasm_memory_size(0) >= 32768) { printf("stopping at 2 GiB by the machine rule: memory.size %u pages after %d blocks, no failure so far\n", (unsigned)__builtin_wasm_memory_size(0), blocks); return 0; }
      if (blocks % 16 == 0 && sz == 64u << 20) printf("  %d blocks, %llu MiB, top pointer %p\n", blocks, total >> 20, p);
    }
  }
  printf("memory.grow(1) now returns %d\n", (int)__builtin_wasm_memory_grow(0, 1));
  fflush(stdout);
  if (!strcmp(mode, "abort")) { fputs("libjs: out of memory\n", stderr); abort(); }
  return 0;
}
