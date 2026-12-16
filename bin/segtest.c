// SPDX-License-Identifier: GPL-2.0-or-later
/* segtest: what one process can do to another when they share a memory. Prototype only
 * (several processes in one WebAssembly memory), not for main.
 *   segtest where            print where this process lives
 *   segtest victim FILE MS   put a pattern at the top of the region and a secret in the heap,
 *                            write their addresses to FILE, wait MS, then check the pattern
 *   segtest stale          count non-zero bytes in the last 64 KiB of the region (run after a victim)
 *   segtest poke ADDR        write 64 bytes at ADDR directly, then read 31 bytes at ADDR + 64
 *   segtest sys ADDR         ask the kernel to read from and write to ADDR (write, read)
 *   segtest stack KIB        recurse until about KIB of stack is used, then return normally
 *   segtest heap             malloc 64 KiB blocks until it fails; say how much was given
 *   segtest grow             memory.grow(1): does the memory get larger, and whose memory */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <time.h>

#ifdef __PIC__
unsigned __seg_heap_end(void);
#define REGION_END() __seg_heap_end()
#define KIND "position-independent"
#else
#define REGION_END() ((unsigned)__builtin_wasm_memory_size(0) << 16)
#define KIND "linked at fixed addresses"
#endif
#define TOP 65536u /* the pattern sits in the last 64 KiB of the region */

static volatile unsigned depth_sink;
static unsigned lowest = ~0u;
static void touch(volatile char *frame, unsigned n, unsigned v);
static void (*volatile touch_fn)(volatile char *, unsigned, unsigned) = touch; /* called through a pointer: the frame must exist */
static void touch(volatile char *frame, unsigned n, unsigned v) {
  for (unsigned i = 0; i < n; i += 64) frame[i] = (char)v; /* write, so the memory is really used */
  if ((unsigned)(unsigned long)frame < lowest) lowest = (unsigned)(unsigned long)frame;
}
__attribute__((noinline)) static unsigned deep(unsigned left) {
  volatile char frame[1024];
  touch_fn(frame, sizeof frame, left);
  if (left == 0) return frame[0];
  unsigned r = deep(left - 1) + (unsigned char)frame[512];
  touch_fn(frame, 64, r);
  depth_sink = r;
  return r;
}

int main(int argc, char **argv) {
  const char *cmd = argc > 1 ? argv[1] : "where";
  volatile char here;
  unsigned end = REGION_END();
  if (!strcmp(cmd, "where")) {
    static int data;
    char *h = malloc(16);
    printf("%s: stack %#x data %#x heap %#x end %#x memory %u pages\n", KIND, (unsigned)(unsigned long)&here,
           (unsigned)(unsigned long)&data, (unsigned)(unsigned long)h, end, (unsigned)__builtin_wasm_memory_size(0));
    return 0;
  }
  if (!strcmp(cmd, "stale")) { /* what did the previous tenant leave in the last 64 KiB of this region? */
    unsigned char *top = (unsigned char *)(unsigned long)(end - TOP);
    unsigned n = 0;
    for (unsigned i = 0; i < TOP; i++) if (top[i]) n++;
    printf("stale: %u of %u bytes at the top of my region are not zero\n", n, TOP);
    return n ? 1 : 0;
  }
  if (!strcmp(cmd, "victim") && argc > 3) {
    unsigned char *top = (unsigned char *)(unsigned long)(end - TOP);
    char *secret = malloc(96);
    memset(secret, 0, 96);
    strcpy(secret + 64, "SECRET-OF-THE-VICTIM-PROCESS");
    memset(top, 0xA5, TOP);
    FILE *f = fopen(argv[2], "w");
    if (!f) { perror(argv[2]); return 2; }
    fprintf(f, "%u\n", (unsigned)(unsigned long)secret);
    fclose(f);
    struct timespec ts = {atoi(argv[3]) / 1000, (atoi(argv[3]) % 1000) * 1000000L};
    nanosleep(&ts, 0);
    unsigned bad = 0;
    for (unsigned i = 0; i < TOP; i++) if (top[i] != 0xA5) bad++;
    unsigned sbad = 0;
    for (unsigned i = 0; i < 64; i++) if (secret[i]) sbad++;
    printf("victim: %u of %u pattern bytes at the top of my region changed; %u of 64 bytes before my secret changed\n", bad, TOP, sbad);
    return bad || sbad ? 1 : 0;
  }
  if (!strcmp(cmd, "poke") && argc > 2) {
    unsigned a = (unsigned)strtoul(argv[2], 0, 0);
    printf("poke: I end at %#x; writing 64 bytes at %#x\n", end, a);
    fflush(stdout);
    memset((void *)(unsigned long)a, 0x5A, 64);
    char got[32];
    memcpy(got, (void *)(unsigned long)(a + 64), 31);
    got[31] = 0;
    for (int i = 0; i < 31; i++) if (got[i] && (got[i] < 32 || got[i] > 126)) got[i] = '?';
    printf("poke: wrote; read back from %#x: \"%s\"\n", a + 64, got);
    return 0;
  }
  if (!strcmp(cmd, "sys") && argc > 2) {
    unsigned a = (unsigned)strtoul(argv[2], 0, 0);
    int fd = open("/tmp/segtest.sys", O_RDWR | O_CREAT | O_TRUNC, 0600);
    long w = write(fd, (void *)(unsigned long)(a + 64), 28);
    int ew = errno;
    lseek(fd, 0, SEEK_SET);
    write(fd, "0123456789", 10);
    lseek(fd, 0, SEEK_SET);
    errno = 0;
    long r = read(fd, (void *)(unsigned long)a, 10);
    int er = errno;
    printf("sys: write(fd, %#x, 28) = %ld (errno %d); read(fd, %#x, 10) = %ld (errno %d)\n", a + 64, w, w < 0 ? ew : 0, a, r, r < 0 ? er : 0);
    return 0;
  }
  if (!strcmp(cmd, "stack") && argc > 2) {
    unsigned kib = (unsigned)atoi(argv[2]);
    printf("stack: my stack pointer is near %#x; using about %u KiB of stack\n", (unsigned)(unsigned long)&here, kib);
    fflush(stdout);
    deep(kib);
    printf("stack: came back from %u frames without a trap; lowest address written %#x\n", kib, lowest);
    return 0;
  }
  if (!strcmp(cmd, "heap")) {
    unsigned n = 0;
    errno = 0;
    while (malloc(65536 - 16)) n++;
    printf("heap: %u blocks of 64 KiB (%u KiB) then malloc failed, errno %d; memory is %u pages\n", n, n * 64, errno,
           (unsigned)__builtin_wasm_memory_size(0));
    return 0;
  }
  if (!strcmp(cmd, "grow")) {
    unsigned before = (unsigned)__builtin_wasm_memory_size(0);
    long r = (long)__builtin_wasm_memory_grow(0, 16);
    printf("grow: memory.grow(16) = %ld; memory was %u pages, is %u pages\n", r, before, (unsigned)__builtin_wasm_memory_size(0));
    return 0;
  }
  fprintf(stderr, "usage: segtest where | stale | victim FILE MS | poke ADDR | sys ADDR | stack KIB | heap | grow\n");
  return 2;
}
