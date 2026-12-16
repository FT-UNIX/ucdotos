// Review reproducers for kernel/mm.c (not part of the PR)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <sys/mman.h>

#define PG 65536u
static int initialised = 12345; /* .data: Linux DONTNEED on a private file mapping restores 12345 */
static unsigned char big[8 * PG] __attribute__((aligned(65536)));

#define R(expr) do { errno = 0; long r_ = (long)(expr); printf("%-60s -> %ld errno %d (%s)\n", #expr, r_, errno, strerror(errno)); } while (0)

int main(void) {
  unsigned char v[4] = {9, 9, 9, 9};
  printf("data starts near %p, big at %p, stack var at %p, memsize %u\n", (void *)&initialised, (void *)big, (void *)v,
         (unsigned)__builtin_wasm_memory_size(0) << 16);
  /* 1. page 0: Linux has nothing mapped there (mmap_min_addr) -> ENOMEM */
  R(madvise((void *)0, PG, MADV_NORMAL));
  R(madvise((void *)0, PG, MADV_DONTNEED));
  R(madvise((void *)0, PG, MADV_WILLNEED));
  R(mincore((void *)0, PG, v));
  printf("   v[0]=%d\n", v[0]);
  R(mlock((void *)0, 1));
  R(msync((void *)0, PG, MS_SYNC));
  /* 2. mincore vector NULL: Linux EFAULT */
  R(mincore(big, PG, (unsigned char *)0));
  /* 3. 4 KiB length on a 64 KiB aligned address zeroes 64 KiB */
  memset(big, 0x5a, sizeof big);
  R(madvise(big, 4096, MADV_DONTNEED));
  printf("   big[4096]=%#x big[65535]=%#x (live data beyond the 4 KiB asked for)\n", big[4096], big[65535]);
  /* 4. DONTNEED on an mlocked range: Linux EINVAL, contents kept */
  memset(big, 0x5a, sizeof big);
  R(mlock(big + PG, PG));
  R(madvise(big + PG, PG, MADV_DONTNEED));
  printf("   big[PG]=%#x\n", big[PG]);
  R(mlockall(MCL_CURRENT | MCL_FUTURE));
  R(madvise(big + 2 * PG, PG, MADV_DONTNEED));
  printf("   big[2PG]=%#x\n", big[2 * PG]);
  R(msync(big, PG, MS_INVALIDATE)); /* Linux: EBUSY on a locked range */
  munlockall();
  /* 6. mincore with a 4 GiB length from big: vector bound */
  unsigned char *vec = malloc(70000);
  memset(vec, 7, 70000);
  unsigned have = ((unsigned)__builtin_wasm_memory_size(0) << 16) - (unsigned)(unsigned long)big;
  R(mincore(big, 0xffffffffu, vec));
  unsigned n1 = 0; while (n1 < 70000 && vec[n1] == 1) n1++;
  printf("   wrote %u ones, mapped pages %u, next byte %d\n", n1, have / PG, vec[n1]);
  /* 7. membarrier */
  printf("membarrier(0, 0, 0) -> %ld\n", (long)__syscall3(SYS_membarrier, 0, 0, 0));
  printf("membarrier(1, 0, 0) -> %ld\n", (long)__syscall3(SYS_membarrier, 1, 0, 0));
  printf("membarrier(8, 0, 0) -> %ld\n", (long)__syscall3(SYS_membarrier, 8, 0, 0));
  printf("membarrier(0, 1, 0) -> %ld\n", (long)__syscall3(SYS_membarrier, 0, 1, 0));
  /* 5. DONTNEED over initialised data */
  unsigned long pg = (unsigned long)&initialised & ~(unsigned long)(PG - 1);
  printf("   initialised=%d before\n", initialised);
  /* only if the page holding it holds nothing we need: skip unless big is in another page */
  fflush(stdout); R(madvise((void *)pg, PG, MADV_DONTNEED));
  printf("   initialised=%d after (Linux: 12345)\n", initialised);
  return 0;
}
