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
 * names and pax headers always keep their data. */
#include "kernel.h"

HOST(image_fetch) int host_image_fetch(u32 id, u32 off, u32 size, u8 *dst); /* 1: filled already; 0: image_filled follows */
HOST(spawn_img) void host_spawn_img(int pid, const u8 *wasm, u32 off, u32 len, int exec); /* wasm NULL: the host reads the bytes itself */

struct ient {
  struct inode *ino; /* NULL once the file stopped being an image file */
  u8 *buf;           /* the block being filled */
  u32 off;           /* where the data starts in the archive */
  waitq wq;
  u64 waiting, failed; /* pids waiting for the fetch / owed the error of the last one */
  u8 wasm, fetching, was_loaded;
};
static struct ient *tab;
static u32 ntab, tabcap;
int image_lazy, image_evict_close;
static int progs_host = 1;
/* figures, read by the host through image_stats() */
static u32 st[16];
enum { ST_LAZY, ST_FILES, ST_BYTES, ST_LOADED, ST_FETCHES, ST_FETCH_BYTES, ST_REFETCHES, ST_REFETCH_BYTES,
       ST_EVICTIONS, ST_EVICT_BYTES, ST_KUSED, ST_KPAGES, ST_FAILED, ST_INLINE_BYTES, ST_HOST_SPAWNS, ST_INDEX_BYTES };

void image_init(const char *cmdline) {
  for (const char *c = cmdline; c && *c; c++) {
    if (!strncmp(c, " -- ", 4)) break;
    if (c != cmdline && c[-1] != ' ') continue;
    if (!strncmp(c, "ucos.image=lazy", 15)) image_lazy = 1;
    if (!strncmp(c, "ucos.progs=kernel", 17)) progs_host = 0;
    if (!strncmp(c, "ucos.evict=close", 16)) image_evict_close = 1;
  }
  st[ST_LAZY] = image_lazy;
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
/* The inode is freed, or its contents are about to change or be replaced. Loaded data stays
 * with the inode as an ordinary owned block. */
void image_forget(struct inode *i) {
  if (!i->iid) return;
  struct ient *e = &tab[i->iid - 1];
  if (i->data) st[ST_LOADED] -= i->size;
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
EXPORT(image_filled) void image_filled(u32 id, int ok) {
  if (!id || id > ntab) return;
  struct ient *e = &tab[id - 1];
  if (!e->fetching) return;
  struct inode *i = e->ino;
  if (i && ok) loaded(e, i);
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
