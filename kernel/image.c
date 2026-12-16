// SPDX-License-Identifier: GPL-2.0-or-later
/* Lazy boot image (prototype, measurements only).
 *
 * With ucos.image=lazy on the command line the boot loader does not hand over the tar
 * archive but its index: every 512-byte header, without the file data that follows it in
 * the archive. vfs_load_tar builds the tree from the headers and gives each regular file an
 * entry here: where its data starts in the archive. The file is marked S_LAZY with
 * data = NULL, the same state a file of the persistent store is in before its first use,
 * and the same three places (open, spawn and execve, truncate) call store_need_data, which
 * comes here for an image file. The host then reads that part of the archive into a fresh
 * block (image_fetch) and reports back (image_filled), by park-and-retry.
 *
 * A file that was written to, truncated or replaced stops being an image file
 * (image_forget): its block is then an ordinary owned one.
 *
 * Eviction: the data of an image file that is unchanged and has no user (no open file, no
 * running program made from it) can be freed and fetched again. image_evict() frees all of
 * those; ucos.evict=close frees each one when its last user goes.
 *
 * Programs: with ucos.progs=host (the default in lazy mode) spawn and execve of an
 * unchanged image file do not bring its bytes into kernel memory. The host compiles the
 * program from its own source of the image, and caches it by archive offset. Whether the
 * file is WebAssembly at all (ENOEXEC otherwise) is a bit the index carries.
 *
 * Index format: the archive's headers in order. Byte 511 of a header (unused in ustar) has
 * bit 0 set when the entry's data follows it in the index (a few small files the kernel
 * reads itself at boot), bit 1 when the data starts with the WebAssembly magic. GNU long
 * names and pax headers always keep their data.
 *
 * Partial fill (second prototype). ucos.image=ranged: opening an image file for reading
 * fetches nothing. A read brings in only the blocks it touches (ucos.block=BYTES, a power
 * of two, 16384 if not given), kept per file in a table of block pointers. Each fetch is
 * one run of missing blocks in one allocation (an extent); extents are freed together,
 * when the file is evicted, filled whole or stops being an image file. Opening for
 * writing, truncate, and spawn or execve through the kernel path fill the file whole as
 * before (the whole file is fetched again; blocks already held are not reused).
 * ucos.image=direct: a read of such a file keeps nothing in the kernel. The host copies
 * the bytes from its source straight into the reading program's memory
 * (image_user, image_user_done).
 *
 * Both are park-and-retry. A read that finds a block missing starts one fetch (or joins
 * the one in flight for that file), parks, and runs again from the start when woken; it
 * moves the file offset only when it has copied everything. A direct read leaves a note
 * in the process (which file, offset, length, buffer, and a sequence number); the retry
 * that finds the note answered returns the length without asking again. The host copies
 * only while the process is still parked in that call, and any signal activity at a
 * system call entry drops the note (signal.c), so a stale answer is never used. */
#include "kernel.h"

HOST(image_fetch) int host_image_fetch(u32 id, u32 off, u32 size, u8 *dst); /* 1: filled already; 0: image_filled follows */
HOST(image_user) int host_image_user(int pid, u32 seq, u32 off, u32 len, u32 ubuf); /* 1: copied already; 0: image_user_done follows; <0: failed */
HOST(spawn_img) void host_spawn_img(int pid, const u8 *wasm, u32 off, u32 len, int exec); /* wasm NULL: the host reads the bytes itself */

struct ient {
  struct inode *ino; /* NULL once the file stopped being an image file */
  u8 *buf;           /* the block being filled */
  u32 off;           /* where the data starts in the archive */
  waitq wq;
  u64 waiting, failed; /* pids waiting for the fetch / owed the error of the last one */
  u8 wasm, fetching, was_loaded; /* fetching: 1 the whole file, 2 a run of blocks */
  u8 **blk;          /* ranged: one pointer per block, NULL = not here; NULL until the first read */
  struct ext *exts;  /* ranged: the allocations the blocks live in */
  u32 fb0, fbn;      /* ranged: the run of blocks being fetched */
  u32 held;          /* ranged: bytes of this file's data held in blocks */
};
struct ext { struct ext *next; u32 len; u8 data[]; };
static struct ient *tab;
static u32 ntab, tabcap;
int image_lazy, image_evict_close;
int image_mode; /* 0 whole, 1 lazy (whole files on first use), 2 ranged (blocks), 3 direct (nothing kept) */
static u32 blk_size = 16384, direct_seq;
static u32 first_blocks = 1; /* ucos.first=N: the first fetch of a file brings at least N blocks (third prototype) */
static int progs_host = 1;
/* figures, read by the host through image_stats() */
static u32 st[24];
enum { ST_LAZY, ST_FILES, ST_BYTES, ST_LOADED, ST_FETCHES, ST_FETCH_BYTES, ST_REFETCHES, ST_REFETCH_BYTES,
       ST_EVICTIONS, ST_EVICT_BYTES, ST_KUSED, ST_KPAGES, ST_FAILED, ST_INLINE_BYTES, ST_HOST_SPAWNS, ST_INDEX_BYTES,
       ST_MODE, ST_BLOCK, ST_BLK_HELD, ST_BLK_FETCHES, ST_BLK_FETCH_BYTES, ST_BLK_TABLES, ST_DIRECT_READS, ST_DIRECT_BYTES };

void image_init(const char *cmdline) {
  for (const char *c = cmdline; c && *c; c++) {
    if (!strncmp(c, " -- ", 4)) break;
    if (c != cmdline && c[-1] != ' ') continue;
    if (!strncmp(c, "ucos.image=lazy", 15)) image_lazy = image_mode = 1;
    if (!strncmp(c, "ucos.image=ranged", 17)) image_lazy = 1, image_mode = 2;
    if (!strncmp(c, "ucos.image=direct", 17)) image_lazy = 1, image_mode = 3;
    if (!strncmp(c, "ucos.block=", 11)) {
      u32 v = 0;
      for (const char *d = c + 11; *d >= '0' && *d <= '9'; d++) v = v * 10 + (*d - '0');
      if (v >= 512 && v <= (1u << 24)) { blk_size = 512; while (blk_size * 2 <= v) blk_size *= 2; } /* a power of two */
    }
    if (!strncmp(c, "ucos.first=", 11)) {
      u32 v = 0;
      for (const char *d = c + 11; *d >= '0' && *d <= '9'; d++) v = v * 10 + (*d - '0');
      if (v >= 1 && v <= 65536) first_blocks = v;
    }
    if (!strncmp(c, "ucos.progs=kernel", 17)) progs_host = 0;
    if (!strncmp(c, "ucos.evict=close", 16)) image_evict_close = 1;
  }
  st[ST_LAZY] = image_lazy; st[ST_MODE] = image_mode; st[ST_BLOCK] = blk_size;
}
void image_note(u32 index_bytes, u32 inline_bytes) { st[ST_INDEX_BYTES] = index_bytes; st[ST_INLINE_BYTES] += inline_bytes; }

/* vfs_load_tar: a regular file of size > 0 whose data stayed in the archive */
int image_add(struct inode *i, u32 off, int wasm) {
  if (ntab == tabcap) {
    u32 c = tabcap ? tabcap * 2 : 2048;
    struct ient *n = krealloc(tab, c * sizeof *n);
    if (!n) return -ENOMEM;
    tab = n; tabcap = c;
  }
  struct ient *e = &tab[ntab++];
  memset(e, 0, sizeof *e);
  e->ino = i; e->off = off; e->wasm = !!wasm;
  i->iid = ntab;
  i->data = NULL; i->cap = 0; i->owned = 0;
  i->sflags |= S_LAZY_BIT;
  st[ST_FILES]++; st[ST_BYTES] += i->size;
  return 0;
}
static void blocks_free(struct ient *e) {
  for (struct ext *x = e->exts, *n; x; x = n) { n = x->next; kfree(x); }
  e->exts = NULL;
  if (e->blk) { kfree(e->blk); e->blk = NULL; st[ST_BLK_TABLES]--; }
  st[ST_BLK_HELD] -= e->held; e->held = 0;
}
/* The inode is freed, or its contents are about to change or be replaced. Loaded data stays
 * with the inode as an ordinary owned block. */
void image_forget(struct inode *i) {
  if (!i->iid) return;
  struct ient *e = &tab[i->iid - 1];
  if (i->data) st[ST_LOADED] -= i->size;
  blocks_free(e);
  st[ST_FILES]--; st[ST_BYTES] -= i->size;
  e->ino = NULL;
  i->iid = 0;
  if (!i->data) i->sflags &= ~S_LAZY_BIT; /* the caller gives it contents (stored ones, or new ones) */
  wq_wake(&e->wq);
}
int image_is_lazy(struct inode *i) { return i->iid && (i->sflags & S_LAZY_BIT); }

static void loaded(struct ient *e, struct inode *i) {
  i->data = e->buf; i->cap = i->size; i->owned = 1;
  i->sflags &= ~S_LAZY_BIT;
  e->buf = NULL; e->fetching = 0;
  blocks_free(e); /* ranged: the whole file is here now */
  st[ST_LOADED] += i->size;
  if (e->was_loaded) { st[ST_REFETCHES]++; st[ST_REFETCH_BYTES] += i->size; }
  e->was_loaded = 1;
}
/* store_need_data for an image file: 0 when the contents are there, else the call parks. */
long image_need_data(struct inode *i) {
  struct ient *e = &tab[i->iid - 1];
  if (!cur) return -EIO; /* nobody to park (kmain): such a file must be in the index whole */
  u64 bit = 1ull << cur->pid;
  if (e->failed & bit) { e->failed &= ~bit; return -EIO; }
  if (!e->fetching) {
    if (!(e->buf = kmalloc(i->size))) return -ENOMEM;
    e->fetching = 1;
    st[ST_FETCHES]++; st[ST_FETCH_BYTES] += i->size;
    if (host_image_fetch(i->iid, e->off, i->size, e->buf)) { loaded(e, i); return 0; }
  }
  e->waiting |= bit;
  wq_add(&e->wq);
  return block(-1);
}
/* ranged: the run of blocks e->fb0.. arrived in the extent e->buf */
static void blocks_loaded(struct ient *e, struct inode *i) {
  struct ext *x = (struct ext *)e->buf;
  x->next = e->exts; e->exts = x;
  for (u32 b = 0; b < e->fbn; b++) e->blk[e->fb0 + b] = x->data + b * blk_size;
  e->held += x->len; st[ST_BLK_HELD] += x->len;
  if (e->was_loaded) { st[ST_REFETCHES]++; st[ST_REFETCH_BYTES] += x->len; }
  e->buf = NULL; e->fetching = 0;
  (void)i;
}
/* direct: park in this read. sleeping == 2 marks "parked in a direct read": every system
 * call entry, a short readv and a preemption set it back to 0, so image_user_done can tell
 * that the process is still inside the very call the bytes are for. */
static long direct_wait(void) {
  long r = block(-1);
  if (r == -ERESTARTSYS && cur->sleeping) cur->sleeping = 2;
  return r;
}
/* direct: the note a process carries while the host copies into its memory */
static long direct_read(struct ient *e, struct inode *i, u32 off, u32 ubuf, u32 len) {
  struct proc *p = cur;
  if (p->img_state && p->img_iid == i->iid && p->img_off == off && p->img_len == len && p->img_ubuf == ubuf) {
    if (p->img_state == 2) { p->img_state = 0; return len; }   /* the retry: the bytes are in its buffer */
    if (p->img_state == 3) { p->img_state = 0; return -EIO; }
    return direct_wait(); /* woken by something else: still on its way */
  }
  p->img_state = 1; p->img_seq = ++direct_seq; /* a note for another read is void from here on */
  p->img_iid = i->iid; p->img_off = off; p->img_len = len; p->img_ubuf = ubuf;
  st[ST_DIRECT_READS]++; st[ST_DIRECT_BYTES] += len;
  int r = host_image_user(p->pid, p->img_seq, e->off + off, len, ubuf);
  if (r == 1) { p->img_state = 0; return len; }
  if (r < 0) { p->img_state = 0; return -EIO; }
  return direct_wait();
}
/* 1: the process still waits for this read, and the host may copy into its memory now */
EXPORT(image_user_done) int image_user_done(int pid, u32 seq, int ok) {
  if (pid <= 0 || pid >= NPROC) return 0;
  struct proc *p = &procs[pid];
  if (p->state != P_RUN || p->img_state != 1 || p->img_seq != seq) return 0;
  /* It left the call (a signal interrupts it, a readv reported what it had, it was
   * preempted before it parked): its buffer is no longer ours to write. The note goes, and
   * a retry asks again. */
  if (p->sleeping != 2 || p->blk_signal) { p->img_state = 0; return 0; }
  p->img_state = ok ? 2 : 3;
  if (!ok) st[ST_FAILED]++;
  host_wake(pid);
  return 1;
}
/* reg_read of an image file whose contents are not in memory (ranged or direct mode): len
 * bytes at off, all of them or none. Returns len, an error, or parks. The caller moves the
 * file offset. */
long image_read(struct inode *i, u32 off, u32 ubuf, u32 len) {
  if (!i->iid) return -EIO;
  struct ient *e = &tab[i->iid - 1];
  u64 bit = 1ull << cur->pid;
  if (e->failed & bit) { e->failed &= ~bit; return -EIO; }
  if (!user_ok(ubuf, len)) return -EFAULT;
  if (image_mode == 3) return direct_read(e, i, off, ubuf, len);
  if (!e->blk) {
    u32 nb = (i->size + blk_size - 1) / blk_size;
    if (!(e->blk = kzalloc(nb * sizeof *e->blk))) return -ENOMEM;
    st[ST_BLK_TABLES]++;
  }
  u32 b0 = off / blk_size, b1 = (off + len - 1) / blk_size;
  for (;;) {
    u32 m = b0;
    while (m <= b1 && e->blk[m]) m++;
    if (m > b1) break; /* every block is here */
    if (e->fetching) goto wait; /* one fetch per file at a time: join it, look again after */
    u32 n = m;
    while (n <= b1 && !e->blk[n]) n++;
    if (first_blocks > 1 && !e->exts) { /* nothing of this file is here yet: fetch at least first_blocks blocks */
      u32 nb = (i->size + blk_size - 1) / blk_size, lim = m + first_blocks < nb ? m + first_blocks : nb;
      while (n < lim && !e->blk[n]) n++;
    }
    u32 lo = m * blk_size, hi = n * blk_size;
    if (hi > i->size || hi < lo) hi = i->size;
    struct ext *x = kmalloc(sizeof *x + (hi - lo));
    if (!x) return -ENOMEM;
    x->len = hi - lo;
    e->buf = (u8 *)x; e->fetching = 2; e->fb0 = m; e->fbn = n - m;
    st[ST_BLK_FETCHES]++; st[ST_BLK_FETCH_BYTES] += hi - lo;
    if (!host_image_fetch(i->iid, e->off + lo, hi - lo, x->data)) goto wait;
    blocks_loaded(e, i);
  }
  for (u32 done = 0; done < len;) {
    u32 at = off + done, b = at / blk_size, in = at & (blk_size - 1);
    u32 n = blk_size - in < len - done ? blk_size - in : len - done;
    if (copy_to_user(ubuf + done, e->blk[b] + in, n)) return -EFAULT;
    done += n;
  }
  return len;
wait:
  e->waiting |= bit;
  wq_add(&e->wq);
  return block(-1);
}
/* open for reading in ranged or direct mode: the file stays as it is */
int image_keep_lazy(struct inode *i, int flags) { return image_mode >= 2 && i->iid && (flags & O_ACCMODE) == O_RDONLY; }

EXPORT(image_filled) void image_filled(u32 id, int ok) {
  if (!id || id > ntab) return;
  struct ient *e = &tab[id - 1];
  if (!e->fetching) return;
  struct inode *i = e->ino;
  if (i && ok && e->fetching == 2) blocks_loaded(e, i);
  else if (i && ok) loaded(e, i);
  else {
    if (i) { kprintf("[image] contents of inode %u could not be fetched\n", i->ino); e->failed |= e->waiting; st[ST_FAILED]++; }
    kfree(e->buf);
    e->buf = NULL; e->fetching = 0;
  }
  e->waiting = 0;
  wq_wake(&e->wq);
}

/* ---- eviction ---- */
static u32 evict(struct inode *i) {
  if (i->iid && !i->refs && !i->data) { /* ranged: the blocks of a file nobody has open */
    struct ient *e = &tab[i->iid - 1];
    u32 n = e->held;
    if (e->fetching || !e->blk) return 0;
    blocks_free(e);
    if (n) { st[ST_EVICTIONS]++; st[ST_EVICT_BYTES] += n; e->was_loaded = 1; }
    return n;
  }
  if (!i->iid || !i->data || i->refs || (i->sflags & S_LAZY_BIT)) return 0;
  kfree(i->data);
  i->data = NULL; i->cap = 0; i->owned = 0;
  i->sflags |= S_LAZY_BIT;
  st[ST_LOADED] -= i->size;
  st[ST_EVICTIONS]++; st[ST_EVICT_BYTES] += i->size;
  return i->size;
}
void image_last_put(struct inode *i) { if (image_evict_close) evict(i); }
EXPORT(image_evict) u32 image_evict(void) {
  u32 freed = 0;
  for (u32 k = 0; k < ntab; k++) if (tab[k].ino) freed += evict(tab[k].ino);
  return freed;
}
EXPORT(image_stats) u32 *image_stats(void) {
  st[ST_KUSED] = kmem_used();
  st[ST_KPAGES] = __builtin_wasm_memory_size(0);
  return st;
}

/* ---- programs ---- */
/* 1: spawn and execve leave this file's bytes with the host */
int image_direct(struct inode *i) { return i->iid && (progs_host || !cur); }
int image_exec_bad(struct inode *exe) { /* not a WebAssembly module: ENOEXEC */
  if (image_direct(exe)) return !tab[exe->iid - 1].wasm;
  return exe->size < 8 || memcmp(exe->data, "\0asm", 4);
}
/* 1: the host was told to start it (cached by archive offset); 0: not an image file */
int image_spawn(int pid, struct inode *exe, int exec) {
  if (!exe->iid) return 0;
  struct ient *e = &tab[exe->iid - 1];
  if (image_direct(exe)) st[ST_HOST_SPAWNS]++;
  host_spawn_img(pid, image_direct(exe) ? NULL : exe->data, e->off, exe->size, exec);
  return 1;
}
