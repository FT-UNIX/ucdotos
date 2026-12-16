// SPDX-License-Identifier: GPL-2.0-or-later
/* ARENA prototype (measurement only, not for main).
 *
 * The contents of a large regular file live outside the kernel's memory, in "arenas". An
 * arena is a WebAssembly memory the host makes on request. The kernel reaches it through a
 * small wasm module that imports the arena and the kernel's memory (boot/host.mjs, AMOD), so
 * a copy is a wasm-to-wasm call, as with the per-process copy shim. An arena is cut into
 * fixed chunks. The kernel keeps the allocator: which chunks are free, and which file owns
 * each used one. An arena whose last chunk is freed is dropped: the kernel tells the host,
 * the host clears every reference, and the engine can free the whole memory.
 *
 * A file kept this way has inode->owned == 2. inode->data then points to a table of u32:
 * t[0] is the number of chunks held, t[1 + c] names the chunk that holds bytes
 * [c * chunk, (c + 1) * chunk) of the file, 0 for a hole. inode->cap is the number of
 * entries after t[0]. Invariant: in every chunk, bytes past the file's size are zero.
 *
 * Boot parameter: ucos.arena=MIN,CHUNK,CAP,MAX,FLAGS,KEEP,CMIN,GROW,SPARE (KiB, KiB, KiB,
 * count, bits, count, KiB, KiB, ms). MIN 0 or no parameter: off. FLAGS: 1 direct copies
 * between an arena and a process (one copy; else through a kernel buffer, two copies),
 * 2 compaction, 4 zero only the ranges that need it, 8 remember the last chunk read (kernel.h,
 * arena_hot), 32 a 4 KiB read-ahead window per open file for small sequential reads (vfs.c). GROW: how much an arena's memory grows at
 * a time, 0 for doubling. SPARE: an arena that became empty is kept this long before it is
 * dropped (one at most), 0 for not at all.
 *
 * With FLAGS 4 the invariant is weaker: bytes past the file's size are unspecified, and
 * whatever makes them visible zeroes them first (a write past the end, a truncate up, a write
 * into a hole in a reused chunk). A file written front to back then never zeroes anything. */
#include "kernel.h"
#include "net.h" /* timers */

#define NARENA 8
#define BOUNCE 65536u

HOST(arena_new) int host_arena_new(int idx, u32 max_pages); /* table slot of r, w, z, g; or -errno */
HOST(arena_drop) void host_arena_drop(int idx);
HOST(arena_pair) int host_arena_pair(int idx, int pid);     /* table slot of in, out (arena <-> process); or -errno */

typedef void (*acopy_fn)(u32 dst, u32 src, u32 len);
typedef void (*afill_fn)(u32 dst, u32 len);
typedef int (*agrow_fn)(u32 pages);
struct owner { struct inode *ino; u32 idx; };
struct arena {
  u8 live, dirty, spare; /* dirty: a chunk was freed since the last settle; spare: empty, waiting to be dropped */
  acopy_fn rd, wr;      /* rd(kernel dst, arena src, len), wr(arena dst, kernel src, len) */
  afill_fn zero;
  agrow_fn grow;
  u32 pages;            /* size of the memory now */
  u32 limit;            /* chunks this arena can ever hold */
  u32 hwm;              /* chunks handed out at least once: [0, hwm) */
  u32 used, nfree;
  u32 *free;            /* stack of freed chunks below hwm (their bytes are stale) */
  struct owner *own;    /* per chunk: the file and the position in it; ino NULL when free */
};
static struct arena arenas[NARENA];
static u32 pair[NPROC][NARENA]; /* table slot of the direct shim for (process, arena), 0: none yet */
static u8 bounce[BOUNCE];

u32 arena_min;
struct arena_hot arena_hot;
u32 arena_flags, arena_shift = 18, arena_wgen;
static u32 a_shift = 18, a_chunk = 1u << 18, a_cap_kb = 65536, a_max = NARENA, a_flags = 3, a_keep, a_cmin = 4u << 20;
static u32 a_grow = 32, a_spare_ms; /* pages; ms */
static u32 st_made, st_dropped, st_moved, st_compactions, st_reused;
static struct ktimer spare_timer;

static void spare_fire(void *arg);
void arena_expose(struct inode *i, u32 from, u32 to);
void arena_setup(const char *cmdline) {
  for (const char *c = cmdline; c && *c; c++) {
    if (!strncmp(c, " -- ", 4)) break;
    if (strncmp(c, "ucos.arena=", 11) || (c != cmdline && c[-1] != ' ')) continue;
    u32 v[9] = {0, 256, 65536, NARENA, 3, 0, 4096, 2048, 0};
    const char *d = c + 11;
    for (int k = 0; k < 9; k++) {
      if (*d < '0' || *d > '9') break;
      u32 n = 0;
      while (*d >= '0' && *d <= '9') n = n * 10 + (*d++ - '0');
      v[k] = n;
      if (*d == ',') d++;
    }
    u32 sh = 12; /* chunk: a power of two, 4 KiB to 16 MiB */
    while (sh < 24 && (1u << sh) < (v[1] << 10)) sh++;
    a_shift = sh; a_chunk = 1u << sh;
    a_cap_kb = v[2] < (a_chunk >> 10) ? (a_chunk >> 10) : v[2];
    if (a_cap_kb > (1u << 21)) a_cap_kb = 1u << 21; /* 2 GiB */
    a_max = v[3] < 1 ? 1 : v[3] > NARENA ? NARENA : v[3];
    a_flags = v[4]; a_keep = v[5]; a_cmin = v[6] << 10;
    a_grow = (v[7] + 63) >> 6; a_spare_ms = v[8];
    arena_min = v[0] << 10;
    arena_flags = a_flags; arena_shift = a_shift;
    return;
  }
}
void arena_proc_attach(int pid) { memset(pair[pid], 0, sizeof pair[pid]); arena_hot.ino = NULL; } /* a new instance: the host has let its shims go */

static inline u32 mkref(int a, u32 c) { return (((u32)a << 24) | c) + 1; }
static inline int ref_a(u32 r) { return (r - 1) >> 24; }
static inline u32 ref_c(u32 r) { return (r - 1) & 0xffffff; }
static inline u32 ref_off(u32 r) { return ref_c(r) << a_shift; }
static inline u32 *tab(struct inode *i) { return (u32 *)(void *)i->data; }

static int arena_make(int idx) {
  struct arena *A = &arenas[idx];
  u32 limit = (u32)(((u64)a_cap_kb << 10) >> a_shift);
  if (limit > 0xffffff) limit = 0xffffff;
  u32 *fr = kmalloc(limit * sizeof *fr);
  struct owner *ow = kzalloc(limit * sizeof *ow);
  if (!fr || !ow) { kfree(fr); kfree(ow); return -ENOMEM; }
  int slot = host_arena_new(idx, (u32)(((u64)limit << a_shift) + 65535) >> 16);
  if (slot <= 0) { kfree(fr); kfree(ow); return -ENOMEM; }
  memset(A, 0, sizeof *A);
  A->rd = (acopy_fn)(usize)slot; A->wr = (acopy_fn)(usize)(slot + 1);
  A->zero = (afill_fn)(usize)(slot + 2); A->grow = (agrow_fn)(usize)(slot + 3);
  A->limit = limit; A->free = fr; A->own = ow; A->live = 1;
  st_made++;
  return 0;
}
static void arena_unmake(int idx) {
  struct arena *A = &arenas[idx];
  host_arena_drop(idx);
  arena_hot.ino = NULL;
  kfree(A->free); kfree(A->own);
  memset(A, 0, sizeof *A);
  for (int p = 0; p < NPROC; p++) pair[p][idx] = 0;
  st_dropped++;
}
/* A chunk for (ino, idx), in any arena but excl. *fresh: its bytes are zero already. */
static u32 chunk_alloc(struct inode *ino, u32 idx, int excl, int *fresh) {
  for (int pass = 0; pass < 2; pass++) {
    for (int a = 0; a < (int)a_max; a++) {
      struct arena *A = &arenas[a];
      if (a == excl) continue;
      if (!A->live) {
        if (!pass || arena_make(a)) continue; /* second pass: no live arena has room, make one */
      }
      u32 c;
      if (A->spare) { A->spare = 0; st_reused++; }
      if (A->nfree) { c = A->free[--A->nfree]; *fresh = 0; }
      else if (A->hwm < A->limit) {
        u32 need = (u32)((((u64)A->hwm + 1) << a_shift) + 65535) >> 16;
        if (need > A->pages) {
          u32 top = (u32)(((u64)A->limit << a_shift) + 65535) >> 16;
          u32 want = a_grow ? A->pages + a_grow : A->pages * 2;
          if (want < need) want = need;
          if (want > top) want = top;
          if (A->grow(want - A->pages) < 0) {
            if (A->grow(need - A->pages) < 0) { A->limit = A->hwm; if (!A->used && !A->hwm) arena_unmake(a); continue; } /* the engine refused: this arena is full */
            want = need;
          }
          A->pages = want;
        }
        c = A->hwm++; *fresh = 1;
      } else continue;
      A->used++;
      A->own[c].ino = ino; A->own[c].idx = idx;
      return mkref(a, c);
    }
  }
  return 0;
}
static void chunk_free(u32 r) {
  struct arena *A = &arenas[ref_a(r)];
  u32 c = ref_c(r);
  A->own[c].ino = NULL;
  A->free[A->nfree++] = c;
  A->used--;
  A->dirty = 1;
  arena_hot.ino = NULL;
}
/* Move every chunk of arena a into the others, then drop it. Stops early if there is no room. */
static void arena_compact(int a) {
  struct arena *A = &arenas[a];
  st_compactions++;
  for (u32 c = 0; c < A->hwm && A->used; c++) {
    struct inode *ino = A->own[c].ino;
    if (!ino) continue;
    int fresh;
    u32 idx = A->own[c].idx, r = chunk_alloc(ino, idx, a, &fresh);
    if (!r) return;
    struct arena *B = &arenas[ref_a(r)];
    for (u32 o = 0; o < a_chunk; o += BOUNCE) {
      u32 n = a_chunk - o < BOUNCE ? a_chunk - o : BOUNCE;
      A->rd((u32)(usize)bounce, (c << a_shift) + o, n);
      B->wr(ref_off(r) + o, (u32)(usize)bounce, n);
    }
    tab(ino)[1 + idx] = r;
    arena_hot.ino = NULL;
    A->own[c].ino = NULL; A->used--; A->free[A->nfree++] = c;
    st_moved++;
  }
}
/* The spare arena's time is up: if nothing took it, it goes. Runs outside any system call. */
static void spare_fire(void *arg) {
  (void)arg;
  for (int a = 0; a < NARENA; a++) if (arenas[a].live && arenas[a].spare && !arenas[a].used) arena_unmake(a);
}
/* After chunks were freed: drop the arenas that became empty, compact the ones mostly empty. */
static void arena_settle(void) {
  for (int a = 0; a < NARENA; a++) {
    struct arena *A = &arenas[a];
    if (!A->live || !A->dirty) continue;
    A->dirty = 0;
    if (A->used && (a_flags & 2) && A->used * 4 <= A->hwm && (u64)(A->hwm - A->used) << a_shift >= a_cmin) arena_compact(a);
    if (A->used) continue;
    u32 empty = 0, spares = 0;
    for (int b = 0; b < NARENA; b++) if (b != a && arenas[b].live && !arenas[b].used) { empty++; spares += arenas[b].spare; }
    if (empty < a_keep || (a_spare_ms && !spares)) { /* kept, empty, for the next file: for good, or for a while */
      A->nfree = 0;
      for (u32 c = A->hwm; c-- > 0;) A->free[A->nfree++] = c;
      if (empty >= a_keep) { A->spare = 1; timer_set(&spare_timer, a_spare_ms, spare_fire, NULL); }
      continue;
    }
    arena_unmake(a);
  }
}

static copy_fn pair_get(int a, int out) {
  u32 s = pair[cur->pid][a];
  if (!s) {
    int r = host_arena_pair(a, cur->pid);
    if (r <= 0) return NULL;
    pair[cur->pid][a] = s = r;
  }
  return (copy_fn)(usize)(s + out);
}
/* user 0: ptr is in kernel memory. user 1: in the current process. 0 or -EFAULT. */
int arena_read(struct inode *i, u32 off, int user, u32 ptr, u32 len) {
  u32 *t = tab(i), mask = a_chunk - 1;
  while (len) {
    u32 c = off >> a_shift, o = off & mask, n = len < a_chunk - o ? len : a_chunk - o;
    u32 r = t && c < i->cap ? t[1 + c] : 0;
    if (!r) { /* a hole */
      if (!user) memset((void *)(usize)ptr, 0, n);
      else {
        memset(bounce, 0, n < BOUNCE ? n : BOUNCE);
        for (u32 d = 0; d < n; d += BOUNCE) if (copy_to_user(ptr + d, bounce, n - d < BOUNCE ? n - d : BOUNCE)) return -EFAULT;
      }
    } else {
      struct arena *A = &arenas[ref_a(r)];
      copy_fn f;
      if (!user) A->rd(ptr, ref_off(r) + o, n);
      else if ((a_flags & 1) && (f = pair_get(ref_a(r), 1))) {
        if (f(ptr, ref_off(r) + o, n)) return -EFAULT;
        if (a_flags & 8) { /* only when this read goes on where the last one ended: random reads gain nothing from it */
          static struct inode *seq_ino; static u32 seq_end;
          if (seq_ino == i && seq_end == off) { arena_hot.ino = i; arena_hot.c = c; arena_hot.base = ref_off(r); arena_hot.slot = pair[cur->pid][ref_a(r)]; arena_hot.pid = cur->pid; }
          seq_ino = i; seq_end = off + n;
        }
      }
      else for (u32 d = 0; d < n; d += BOUNCE) {
        u32 m = n - d < BOUNCE ? n - d : BOUNCE;
        A->rd((u32)(usize)bounce, ref_off(r) + o + d, m);
        if (copy_to_user(ptr + d, bounce, m)) return -EFAULT;
      }
    }
    off += n; ptr += n; len -= n;
  }
  return 0;
}
/* 0, -EFAULT, or -ENOSPC (no chunk: the caller must cut back what lies past the size) */
int arena_write(struct inode *i, u32 off, int user, u32 ptr, u32 len) {
  u32 mask = a_chunk - 1;
  arena_wgen++;
  if (off > i->size) arena_expose(i, i->size, off); /* the gap up to the write becomes part of the file */
  while (len) {
    u32 c = off >> a_shift, o = off & mask, n = len < a_chunk - o ? len : a_chunk - o;
    if (!i->data || c >= i->cap) { /* the table grows */
      u32 cap = i->cap < 16 ? 16 : i->cap;
      while (cap <= c) cap *= 2;
      u32 *nt = kzalloc((1 + cap) * sizeof *nt);
      if (!nt) return -ENOSPC;
      if (i->data) { memcpy(nt, i->data, (1 + i->cap) * sizeof *nt); kfree(i->data); }
      i->data = (u8 *)nt; i->cap = cap;
    }
    u32 *t = tab(i), r = t[1 + c];
    if (!r) {
      int fresh;
      r = chunk_alloc(i, c, -1, &fresh);
      if (!r) return -ENOSPC;
      t[1 + c] = r; t[0]++;
      if (!fresh && n != a_chunk) { /* a reused chunk holds old bytes */
        struct arena *Z = &arenas[ref_a(r)];
        if (!(a_flags & 4)) Z->zero(ref_off(r), a_chunk);
        else {
          u64 base = (u64)c << a_shift; /* in the file */
          if (o) Z->zero(ref_off(r), o); /* below the write: it was a hole */
          if (base + o + n < i->size) { /* above it, as far as the file reaches: also a hole */
            u64 end = i->size - base < a_chunk ? i->size - base : a_chunk;
            Z->zero(ref_off(r) + o + n, (u32)end - o - n);
          }
        }
      }
    }
    struct arena *A = &arenas[ref_a(r)];
    copy_fn f;
    if (!user) A->wr(ref_off(r) + o, ptr, n);
    else if ((a_flags & 1) && (f = pair_get(ref_a(r), 0))) { if (f(ref_off(r) + o, ptr, n)) return -EFAULT; }
    else for (u32 d = 0; d < n; d += BOUNCE) {
      u32 m = n - d < BOUNCE ? n - d : BOUNCE;
      if (copy_from_user(bounce, ptr + d, m)) return -EFAULT;
      A->wr(ref_off(r) + o + d, (u32)(usize)bounce, m);
    }
    off += n; ptr += n; len -= n;
  }
  return 0;
}
/* FLAGS 4: the file is about to reach from `from` (its size) up to `to`. Only the chunk that
 * holds the old end can have stale bytes there: every chunk past it was freed by truncate. */
void arena_expose(struct inode *i, u32 from, u32 to) {
  arena_wgen++;
  if (!(a_flags & 4)) return;
  u32 *t = tab(i), c = from >> a_shift, o = from & (a_chunk - 1);
  if (!o || !t || c >= i->cap || !t[1 + c]) return;
  u32 n = to - from < a_chunk - o ? to - from : a_chunk - o;
  arenas[ref_a(t[1 + c])].zero(ref_off(t[1 + c]) + o, n);
}
/* Free the chunks past size and zero the rest of the last one. size 0: the table goes too. */
void arena_trunc(struct inode *i, u32 size) {
  u32 *t = tab(i);
  arena_wgen++; arena_hot.ino = NULL;
  if (!t) return;
  u32 keep = (u32)(((u64)size + a_chunk - 1) >> a_shift);
  for (u32 c = keep; c < i->cap && t[0]; c++) if (t[1 + c]) { chunk_free(t[1 + c]); t[1 + c] = 0; t[0]--; }
  if (!size) { kfree(t); i->data = NULL; i->cap = 0; }
  else if (!(a_flags & 4) && (size & (a_chunk - 1)) && keep - 1 < i->cap && t[keep]) {
    u32 r = t[keep], o = size & (a_chunk - 1);
    arenas[ref_a(r)].zero(ref_off(r) + o, a_chunk - o);
  }
  arena_settle();
}
/* 512-byte blocks held by i; i NULL: by all files */
u32 arena_blocks(struct inode *i) {
  u32 n = 0;
  if (i) n = i->data ? tab(i)[0] : 0;
  else for (int a = 0; a < NARENA; a++) n += arenas[a].used;
  return n << (a_shift - 9);
}
int arena_status(char *buf, u32 cap) {
  u32 live = 0, pages = 0, spare = 0;
  for (int a = 0; a < NARENA; a++) if (arenas[a].live) { live++; pages += arenas[a].pages; if (arenas[a].spare) spare += arenas[a].pages; }
  return snprintf(buf, cap, "ArenaFiles:     %8u kB\nArenaMemory:    %8u kB\nArenas:         %8u\nArenaMade:      %8u\nArenaDropped:   %8u\nArenaMoved:     %8u kB\nArenaCompact:   %8u\nArenaReused:    %8u\nArenaSpare:     %8u kB\n",
                  arena_blocks(NULL) / 2, pages * 64, live, st_made, st_dropped, st_moved << (a_shift - 10), st_compactions, st_reused, spare * 64);
}
