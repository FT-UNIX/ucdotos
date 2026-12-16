// SPDX-License-Identifier: GPL-2.0-or-later
/* PROTOTYPE test (recycled process memories, measurement only, not for main).
 *   stalecheck write   leaves a marker on the heap and deep in the stack, then exits
 *   stalecheck scan    looks at the memory it was given, before using it: the stack region
 *                      well below the stack pointer and everything from __heap_base to the
 *                      end of memory must be zero in a new process
 * scan prints the memory size, the count of non-zero bytes in each region and the first
 * text it finds, and exits 0 when both regions are clean, 1 when not. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
extern unsigned char __heap_base;
#define MARK "SECRET-OF-THE-PREVIOUS-PROCESS"
__attribute__((noinline)) static unsigned deep(volatile unsigned char *sink) {
  volatile unsigned char big[600 * 1024]; /* reaches down to about 400 KiB of the 1 MiB stack */
  for (unsigned i = 0; i < sizeof big; i++) big[i] = 0xa5;
  memcpy((void *)(big + 4096), MARK, sizeof MARK);
  *sink = big[12345];
  return big[777];
}
int main(int argc, char **argv) {
  if (argc > 1 && !strcmp(argv[1], "write")) {
    volatile unsigned char sink;
    unsigned n = 256 * 1024;
    char *h = malloc(n);
    if (!h) return 2;
    memset(h, 0x5a, n);
    memcpy(h + 100, MARK, sizeof MARK);
    deep(&sink);
    printf("write: marker left at heap %p, memory %u pages\n", (void *)h, (unsigned)__builtin_wasm_memory_size(0));
    return 0;
  }
  /* scan: no malloc and no printf before the counting is done */
  unsigned pages = __builtin_wasm_memory_size(0);
  unsigned char *end = (unsigned char *)((unsigned long)pages << 16);
  unsigned char *hb = (unsigned char *)(((unsigned long)&__heap_base + 15) & ~15ul);
  unsigned stack_dirty = 0, heap_dirty = 0;
  const unsigned char *first = 0;
  for (unsigned char *p = (unsigned char *)4096; p < (unsigned char *)(768 * 1024); p++) if (*p) { stack_dirty++; if (!first && *p == 'S') first = p; }
  for (unsigned char *p = hb; p < end; p++) if (*p) { heap_dirty++; if (!first && *p == 'S') first = p; }
  char found[40] = "";
  if (first) { memcpy(found, first, sizeof found - 1); for (unsigned i = 0; i < sizeof found - 1; i++) if (found[i] && (found[i] < 32 || found[i] > 126)) found[i] = 0; }
  printf("scan: memory %u pages, stack region non-zero bytes %u, heap region non-zero bytes %u, text found: \"%s\"\n",
         pages, stack_dirty, heap_dirty, found);
  return stack_dirty || heap_dirty ? 1 : 0;
}
