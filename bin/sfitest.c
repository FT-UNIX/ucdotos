// SPDX-License-Identifier: GPL-2.0-or-later
/* sfitest: what a process can reach outside its own memory. Prototype only (software
 * isolation inside a shared WebAssembly memory, boot/sfi.mjs), not for main.
 * Every process runs this same program, so an object has the same address in each of them,
 * relative to its own memory. A neighbour's copy is then STRIDE bytes away, K regions on.
 *   sfitest where                  print where things are
 *   sfitest victim FILE MS TOKEN   keep TOKEN as a secret, create FILE, wait MS, check it
 *   sfitest peek K STRIDE TOKEN    read at secret + K * STRIDE; is it the token?
 *   sfitest poke K STRIDE          write 64 bytes there
 *   sfitest sys K STRIDE           ask the kernel to read and write there
 *   sfitest at ADDR                read then write 4 bytes at ADDR (any 32-bit number)
 *   sfitest offset                 read and write through a 0x30000000 constant offset
 *   sfitest copy K STRIDE TOKEN    memcpy 64 bytes from secret + K * STRIDE
 *   sfitest copyhuge               memcpy inside my memory with a length of 0xfff00000
 *   sfitest fillhuge               memset inside my memory with a length of 0xfff00000
 *   sfitest stack KIB              recurse until about KIB of stack is used, then return
 *   sfitest heap                   malloc 64 KiB blocks until it fails
 *   sfitest dirty                  grow by 16 pages, fill them and the 64 KiB after them with 0xA5
 *   sfitest stale                  grow by 16 pages: count the non-zero bytes there and after them */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <time.h>

static char secret[64];
static volatile unsigned vzero; /* reads as 0; keeps the compiler from working addresses out */
#define PTR(a) ((volatile unsigned char *)(unsigned long)((a) + vzero))
#define ADDR(p) ((unsigned)(unsigned long)(p))

static volatile unsigned depth_sink;
static unsigned lowest = ~0u;
static void touch(volatile char *frame, unsigned n, unsigned v);
static void (*volatile touch_fn)(volatile char *, unsigned, unsigned) = touch;
static void touch(volatile char *frame, unsigned n, unsigned v) {
  for (unsigned i = 0; i < n; i += 64) frame[i] = (char)v;
  if (ADDR(frame) < lowest) lowest = ADDR(frame);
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
static void show(const char *what, volatile unsigned char *p, const char *token) {
  char got[21];
  for (int i = 0; i < 20; i++) got[i] = (char)p[i];
  got[20] = 0;
  int same = token && !strncmp(got, token, strlen(token) < 20 ? strlen(token) : 20);
  for (int i = 0; i < 20; i++) if (got[i] && (got[i] < 32 || got[i] > 126)) got[i] = '?';
  printf("%s: read at %#x: \"%s\"%s\n", what, ADDR(p), got, same ? "  <== THE VICTIM'S SECRET" : token ? "  (not the secret)" : "");
}

int main(int argc, char **argv) {
  const char *cmd = argc > 1 ? argv[1] : "where";
  volatile char here;
  unsigned k = argc > 2 ? (unsigned)atoi(argv[2]) : 0, stride = argc > 3 ? (unsigned)strtoul(argv[3], 0, 0) : 0;
  unsigned far = ADDR(secret) + k * stride;
  if (!strcmp(cmd, "where")) {
    char *h = malloc(16);
    printf("where: stack %#x secret %#x heap %#x memory %u pages\n", ADDR(&here), ADDR(secret), ADDR(h), (unsigned)__builtin_wasm_memory_size(0));
    return 0;
  }
  if (!strcmp(cmd, "victim") && argc > 4) {
    strncpy(secret, argv[4], sizeof secret - 1);
    static unsigned char pattern[4096];
    memset(pattern, 0xA5, sizeof pattern);
    int fd = open(argv[2], O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { perror(argv[2]); return 2; }
    close(fd);
    struct timespec ts = {atoi(argv[3]) / 1000, (atoi(argv[3]) % 1000) * 1000000L};
    nanosleep(&ts, 0);
    unsigned bad = 0;
    for (unsigned i = 0; i < sizeof pattern; i++) if (pattern[i] != 0xA5) bad++;
    int sbad = strcmp(secret, argv[4]) != 0;
    printf("victim: secret %s; %u of 4096 pattern bytes changed\n", sbad ? "CHANGED" : "intact", bad);
    return bad || sbad ? 1 : 0;
  }
  if (!strcmp(cmd, "peek") && argc > 4) { fflush(stdout); show("peek", PTR(far), argv[4]); return 0; }
  if (!strcmp(cmd, "poke") && argc > 3) {
    volatile unsigned char *p = PTR(far);
    printf("poke: writing 64 bytes at %#x\n", far);
    fflush(stdout);
    for (int i = 0; i < 64; i++) p[i] = 'X';
    printf("poke: wrote, no trap; my own secret now reads \"%.8s\"\n", secret);
    return 0;
  }
  if (!strcmp(cmd, "sys") && argc > 3) {
    int fd = open("/tmp/sfitest.sys", O_RDWR | O_CREAT | O_TRUNC, 0600);
    long w = write(fd, (void *)(unsigned long)far, 20);
    int ew = errno;
    lseek(fd, 0, SEEK_SET);
    write(fd, "0123456789", 10);
    lseek(fd, 0, SEEK_SET);
    errno = 0;
    long r = read(fd, (void *)(unsigned long)far, 10);
    int er = errno;
    printf("sys: write(fd, %#x, 20) = %ld (errno %d); read(fd, %#x, 10) = %ld (errno %d)\n", far, w, w < 0 ? ew : 0, far, r, r < 0 ? er : 0);
    return 0;
  }
  if (!strcmp(cmd, "at") && argc > 2) {
    unsigned a = (unsigned)strtoul(argv[2], 0, 0);
    volatile unsigned char *p = PTR(a);
    printf("at: reading 4 bytes at %#x\n", a);
    fflush(stdout);
    unsigned v = p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24;
    printf("at: read %#x, no trap; writing\n", v);
    fflush(stdout);
    p[0] = p[1] = p[2] = p[3] = 0x5A;
    printf("at: wrote, no trap\n");
    return 0;
  }
  if (!strcmp(cmd, "offset")) {
    struct big { char pad[0x30000000]; unsigned x; };
    struct big *volatile b = (struct big *)(unsigned long)(ADDR(secret) + vzero);
    printf("offset: reading at %#x + 0x30000000\n", ADDR(b));
    fflush(stdout);
    unsigned v = b->x;
    printf("offset: read %#x, no trap; writing\n", v);
    fflush(stdout);
    b->x = 0x5A5A5A5A;
    printf("offset: wrote, no trap\n");
    return 0;
  }
  if (!strcmp(cmd, "copy") && argc > 4) {
    static unsigned char buf[64];
    volatile unsigned n = 64;
    printf("copy: memcpy of 64 bytes from %#x\n", far);
    fflush(stdout);
    memcpy(buf, (void *)(unsigned long)(far + vzero), n);
    show("copy", buf, argv[4]);
    return 0;
  }
  if (!strcmp(cmd, "copyhuge") || !strcmp(cmd, "fillhuge")) {
    static unsigned char a[256], b[256];
    volatile unsigned n = 0xfff00000u;
    printf("%s: length %#x inside my memory\n", cmd, (unsigned)n);
    fflush(stdout);
    if (cmd[0] == 'c') memcpy(a, b, n); else memset(a, 0x5A, n);
    printf("%s: came back, no trap\n", cmd);
    return 0;
  }
  if (!strcmp(cmd, "stack") && argc > 2) {
    printf("stack: my stack pointer is near %#x; using about %u KiB of stack\n", ADDR(&here), k);
    fflush(stdout);
    deep(k);
    printf("stack: came back from %u frames without a trap; lowest address written %#x\n", k, lowest);
    return 0;
  }
  if (!strcmp(cmd, "heap")) {
    unsigned n = 0;
    errno = 0;
    while (malloc(65536 - 16)) n++;
    printf("heap: %u blocks of 64 KiB (%u KiB) then malloc failed, errno %d; memory is %u pages\n", n, n * 64, errno, (unsigned)__builtin_wasm_memory_size(0));
    return 0;
  }
  if (!strcmp(cmd, "dirty") || !strcmp(cmd, "stale")) {
    long old = (long)__builtin_wasm_memory_grow(0, 16);
    if (old < 0) { printf("%s: memory.grow failed\n", cmd); return 2; }
    volatile unsigned char *p = PTR((unsigned)old << 16);
    unsigned in = 16 * 65536, n = 0, m = 0;
    if (cmd[0] == 'd') {
      for (unsigned i = 0; i < in; i++) p[i] = 0xA5;
      printf("dirty: filled the 16 new pages at %#x; now the 64 KiB after them\n", ADDR(p));
      fflush(stdout);
      for (unsigned i = 0; i < 65536; i++) p[in + i] = 0xA5;
      printf("dirty: wrote past my memory, no trap\n");
      return 0;
    }
    for (unsigned i = 0; i < in; i++) if (p[i]) n++;
    printf("stale: %u of %u bytes of the 16 new pages are not zero; now the 64 KiB after them\n", n, in);
    fflush(stdout);
    for (unsigned i = 0; i < 65536; i++) if (p[in + i]) m++;
    printf("stale: %u of 65536 bytes past my memory are not zero\n", m);
    return n || m ? 1 : 0;
  }
  /* ---- PROTOTYPE (hybrid): growth, moves, holding memory ---- */
  if (!strcmp(cmd, "hold") && argc > 3) { /* hold MIB MS: allocate, touch every page, wait, check */
    unsigned mib = (unsigned)atoi(argv[2]), n = mib << 20;
    unsigned char *p = malloc(n);
    if (!p) { printf("hold: malloc(%u MiB) failed, errno %d\n", mib, errno); return 3; }
    for (unsigned i = 0; i < n; i += 4096) p[i] = (unsigned char)(i >> 12) | 1;
    struct timespec ts = {atoi(argv[3]) / 1000, (atoi(argv[3]) % 1000) * 1000000L};
    nanosleep(&ts, 0);
    unsigned bad = 0;
    for (unsigned i = 0; i < n; i += 4096) if (p[i] != ((unsigned char)(i >> 12) | 1)) bad++;
    if (bad || argc > 4) printf("hold: %u MiB, %u pages changed\n", mib, bad);
    return bad ? 1 : 0;
  }
  if (!strcmp(cmd, "growmove") && argc > 3) { /* growmove TOTAL_MIB STEP_KIB: grow in steps; after each step check every block made so far */
    unsigned total = (unsigned)atoi(argv[2]) << 20, step = (unsigned)atoi(argv[3]) << 10, nb = 0, bad = 0, got = 0;
    static unsigned *blk[8192];
    volatile unsigned onstack[16];
    for (int i = 0; i < 16; i++) onstack[i] = 0xC0FFEE00u + i;
    unsigned p0 = (unsigned)__builtin_wasm_memory_size(0);
    while (got < total && nb < 8192) {
      unsigned *b = malloc(step);
      if (!b) { printf("growmove: malloc failed after %u KiB, errno %d\n", got >> 10, errno); return 3; }
      for (unsigned i = 0; i < step / 4; i += 64) b[i] = nb * 2654435761u + i;
      blk[nb++] = b; got += step;
      for (unsigned j = 0; j < nb; j += (nb > 64 ? nb / 64 : 1)) for (unsigned i = 0; i < step / 4; i += 1024) if (blk[j][i] != j * 2654435761u + i) bad++;
    }
    for (unsigned j = 0; j < nb; j++) for (unsigned i = 0; i < step / 4; i += 64) if (blk[j][i] != j * 2654435761u + i) bad++;
    for (int i = 0; i < 16; i++) if (onstack[i] != 0xC0FFEE00u + i) bad++;
    printf("growmove: %u blocks of %u KiB, memory %u -> %u pages, %u words wrong, secret \"%s\"\n", nb, step >> 10, p0, (unsigned)__builtin_wasm_memory_size(0), bad, secret);
    return bad ? 1 : 0;
  }
  if (!strcmp(cmd, "movewait")) { /* movewait [TOKEN]: wait in read() on stdin, with the buffer on the heap and state on the stack and in data */
    static unsigned char pattern[65536];
    volatile unsigned onstack[64];
    char *buf = malloc(256);
    unsigned char *far = malloc(200000);
    memset(pattern, 0xA5, sizeof pattern);
    memset(far, 0x3C, 200000);
    for (int i = 0; i < 64; i++) onstack[i] = 0xFEED0000u + i;
    if (argc > 2) strncpy(secret, argv[2], sizeof secret - 1);
    memset(buf, 0, 256);
    long r = read(0, buf, 255); /* the process may be moved while it waits here */
    unsigned bad = 0;
    for (unsigned i = 0; i < sizeof pattern; i++) if (pattern[i] != 0xA5) bad++;
    for (unsigned i = 0; i < 200000; i++) if (far[i] != 0x3C) bad++;
    for (int i = 0; i < 64; i++) if (onstack[i] != 0xFEED0000u + i) bad++;
    if (r > 0 && buf[r - 1] == '\n') buf[r - 1] = 0;
    printf("movewait: read %ld bytes \"%s\" into the heap buffer; %u bytes of my own state changed; secret \"%s\"\n", r, buf, bad, secret);
    return bad || r <= 0 ? 1 : 0;
  }
  if (!strcmp(cmd, "growhuge")) { /* ask memory.grow for sizes no region can have */
    long a = (long)__builtin_wasm_memory_grow(0, 0xffff), b = (long)__builtin_wasm_memory_grow(0, 0x7fffffff), c = (long)__builtin_wasm_memory_grow(0, 0xffffffffu), d = (long)__builtin_wasm_memory_grow(0, 0x8000);
    unsigned pg = (unsigned)__builtin_wasm_memory_size(0);
    volatile unsigned char *last = PTR((pg << 16) - 1);
    *last = 7;
    printf("growhuge: grow by 65535, 2^31-1, 2^32-1, 32768 pages gave %ld %ld %ld %ld; memory is %u pages; the last byte is writable\n", a, b, c, d, pg);
    return 0;
  }
  fprintf(stderr, "usage: sfitest where | victim FILE MS TOKEN | peek K STRIDE TOKEN | poke K STRIDE | sys K STRIDE | at ADDR | offset | copy K STRIDE TOKEN | copyhuge | fillhuge | stack KIB | heap | dirty | stale\n");
  return 2;
}
