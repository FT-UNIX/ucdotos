// SPDX-License-Identifier: GPL-2.0-or-later
/* libarc: archives and compression (ar, tar, gzip, xz, zstd) and hashes.
 * This is the interface contract. The package manager codes against it.
 * The block between "contract" markers is the agreed text, unchanged. */
#ifndef ARC_H
#define ARC_H

/* ---- contract ---- */
typedef long (*arc_src)(void *ctx, void *buf, unsigned long n);   /* bytes read, 0 at end, <0 on error */
enum { ARC_AUTO, ARC_RAW, ARC_GZIP, ARC_XZ, ARC_ZSTD, ARC_ZLIB };
typedef struct arc_stream arc_stream;
arc_stream *arc_open(int format, arc_src src, void *ctx);
long arc_read(arc_stream *s, void *buf, unsigned long n);          /* decompressed bytes, 0 at end, <0 on error */
const char *arc_error(arc_stream *s);
void arc_close(arc_stream *s);
arc_stream *arc_open_fd(int format, int fd);
typedef struct { char name[64]; unsigned long size; } ar_member;
int ar_begin(arc_src src, void *ctx);                              /* 0 or -1 */
int ar_next(arc_src src, void *ctx, ar_member *m);                 /* 1 member, 0 end, -1 bad */
int ar_skip_pad(arc_src src, void *ctx, const ar_member *m);
typedef struct { char path[4096], link[4096]; unsigned mode, uid, gid; unsigned long long size; long long mtime;
                 char type; unsigned devmajor, devminor; char uname[32], gname[32]; } tar_entry;
int tar_next(arc_stream *s, tar_entry *e);                         /* 1 entry, 0 end, -1 bad */
long tar_read(arc_stream *s, void *buf, unsigned long n);          /* current entry's data; 0 when done */
typedef struct { unsigned long long len; unsigned int h[8]; unsigned char buf[64]; unsigned n; } arc_sha256;
void arc_sha256_init(arc_sha256 *c); void arc_sha256_update(arc_sha256 *c, const void *p, unsigned long n);
void arc_sha256_final(arc_sha256 *c, unsigned char out[32]);
/* arc_md5_* and arc_sha512_* have the same three-call shape */
/* ---- end of contract ---- */

/* The contract names arc_md5_* and arc_sha512_* without spelling them out.
 * These declarations are the package manager's reading of that line. The
 * struct layouts are a guess: if the real library lays them out differently,
 * its definitions win and these go. Only the call shapes matter to callers. */
#ifndef ARC_HAVE_MD5_SHA512
typedef struct { unsigned long long len; unsigned int h[4]; unsigned char buf[64]; unsigned n; } arc_md5;
void arc_md5_init(arc_md5 *c); void arc_md5_update(arc_md5 *c, const void *p, unsigned long n);
void arc_md5_final(arc_md5 *c, unsigned char out[16]);
typedef struct { unsigned long long len; unsigned long long h[8]; unsigned char buf[128]; unsigned n; } arc_sha512;
void arc_sha512_init(arc_sha512 *c); void arc_sha512_update(arc_sha512 *c, const void *p, unsigned long n);
void arc_sha512_final(arc_sha512 *c, unsigned char out[64]);
#endif

#endif
