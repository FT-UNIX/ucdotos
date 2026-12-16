// SPDX-License-Identifier: GPL-2.0-or-later
/* TEMPORARY STAND-IN for libarc. Throw this file away when the real library
 * is merged. It exists only so the package manager can be built and tested
 * before then. Nothing else may depend on how it works.
 *
 * What it does:
 *  - raw (uncompressed) streams everywhere;
 *  - compressed streams on the HOST ONLY, by copying the input to a temporary
 *    file and reading the output of the host's `gzip -dc`, `xz -dc` or
 *    `zstd -dc` through popen. On UC.OS compressed streams fail with an error;
 *  - a small ar reader and a ustar/GNU/pax tar reader;
 *  - SHA-256, SHA-512 and MD5 written from their published specifications
 *    (FIPS 180-4, RFC 1321). */
#include "arc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct arc_stream {
  int format;
  arc_src src;
  void *ctx;
  unsigned char peek[8];
  int npeek, ppos;
  FILE *pipe;             /* host decompressor output */
  char tmp[64];
  const char *err;
  /* tar state */
  unsigned long long left, pad;
  char longname[4096], longlink[4096];
  int have_longname, have_longlink;
  long long pax_size;
};

static long src_read(arc_stream *s, void *buf, unsigned long n) {
  if (s->ppos < s->npeek) {
    unsigned long k = s->npeek - s->ppos;
    if (k > n) k = n;
    memcpy(buf, s->peek + s->ppos, k);
    s->ppos += k;
    return k;
  }
  return s->src(s->ctx, buf, n);
}

static int detect(const unsigned char *p, int n) {
  if (n >= 2 && p[0] == 0x1f && p[1] == 0x8b) return ARC_GZIP;
  if (n >= 6 && !memcmp(p, "\xfd" "7zXZ\0", 6)) return ARC_XZ;
  if (n >= 4 && !memcmp(p, "\x28\xb5\x2f\xfd", 4)) return ARC_ZSTD;
  if (n >= 2 && p[0] == 0x78 && ((p[0] << 8) | p[1]) % 31 == 0) return ARC_ZLIB;
  return ARC_RAW;
}

arc_stream *arc_open(int format, arc_src src, void *ctx) {
  arc_stream *s = calloc(1, sizeof *s);
  if (!s) return 0;
  s->src = src; s->ctx = ctx; s->pax_size = -1;
  if (format == ARC_AUTO) {
    while (s->npeek < 6) {
      long r = src(ctx, s->peek + s->npeek, 6 - s->npeek);
      if (r <= 0) break;
      s->npeek += r;
    }
    format = detect(s->peek, s->npeek);
  }
  s->format = format;
  if (format == ARC_RAW) return s;
#ifdef __wasm__
  s->err = "compressed data needs the real libarc (stand-in)";
  return s;
#else
  const char *cmd = format == ARC_GZIP ? "gzip -dc" : format == ARC_XZ ? "xz -dc" : format == ARC_ZSTD ? "zstd -dcq" : 0;
  if (!cmd) { s->err = "zlib streams are not supported by the stand-in"; return s; }
  const char *td = getenv("TMPDIR");
  snprintf(s->tmp, sizeof s->tmp, "%s/arcXXXXXX", td && strlen(td) < 40 ? td : "/tmp");
  int fd = mkstemp(s->tmp);
  if (fd < 0) { s->err = "cannot create a temporary file"; return s; }
  char buf[65536];
  long r;
  while ((r = src_read(s, buf, sizeof buf)) > 0)
    if (write(fd, buf, r) != r) { s->err = "write error"; break; }
  close(fd);
  if (r < 0) s->err = "read error";
  char line[256];
  snprintf(line, sizeof line, "%s < '%s' 2>/dev/null", cmd, s->tmp);
  s->pipe = popen(line, "r");
  if (!s->pipe) s->err = "cannot start the host decompressor";
  return s;
#endif
}

static long fd_src(void *ctx, void *buf, unsigned long n) { return read((int)(long)ctx, buf, n); }
arc_stream *arc_open_fd(int format, int fd) { return arc_open(format, fd_src, (void *)(long)fd); }

long arc_read(arc_stream *s, void *buf, unsigned long n) {
  if (s->err) return -1;
  if (s->format == ARC_RAW) return src_read(s, buf, n);
  if (!s->pipe) return -1;
  size_t r = fread(buf, 1, n, s->pipe);
  if (r == 0 && ferror(s->pipe)) { s->err = "decompressor read error"; return -1; }
  if (r == 0) {
    int st = pclose(s->pipe);
    s->pipe = 0;
    if (st != 0) { s->err = "corrupt compressed data"; return -1; }
    s->format = -1;
  }
  return r;
}
const char *arc_error(arc_stream *s) { return s->err ? s->err : "no error"; }
void arc_close(arc_stream *s) {
  if (!s) return;
  if (s->pipe) pclose(s->pipe);
  if (s->tmp[0]) unlink(s->tmp);
  free(s);
}

/* ---- ar ---- */
static int read_full(arc_src src, void *ctx, void *buf, unsigned long n) {
  unsigned long got = 0;
  while (got < n) {
    long r = src(ctx, (char *)buf + got, n - got);
    if (r <= 0) return got == 0 && r == 0 ? 0 : -1;
    got += r;
  }
  return 1;
}
int ar_begin(arc_src src, void *ctx) {
  char m[8];
  return read_full(src, ctx, m, 8) == 1 && !memcmp(m, "!<arch>\n", 8) ? 0 : -1;
}
int ar_next(arc_src src, void *ctx, ar_member *m) {
  char h[60];
  int r = read_full(src, ctx, h, 60);
  if (r <= 0) return r;
  if (h[58] != '`' || h[59] != '\n') return -1;
  int n = 16;
  while (n > 0 && (h[n - 1] == ' ')) n--;
  if (n > 0 && h[n - 1] == '/' && !(n == 1)) n--; /* GNU style "name/" */
  memcpy(m->name, h, n);
  m->name[n] = 0;
  unsigned long sz = 0;
  for (int i = 48; i < 58 && h[i] != ' '; i++) {
    if (h[i] < '0' || h[i] > '9') return -1;
    sz = sz * 10 + (h[i] - '0');
  }
  m->size = sz;
  return 1;
}
int ar_skip_pad(arc_src src, void *ctx, const ar_member *m) {
  char c;
  if (m->size & 1) return read_full(src, ctx, &c, 1) == 1 ? 0 : -1;
  return 0;
}

/* ---- tar ---- */
static int s_full(arc_stream *s, void *buf, unsigned long n) {
  unsigned long got = 0;
  while (got < n) {
    long r = arc_read(s, (char *)buf + got, n - got);
    if (r <= 0) return got == 0 && r == 0 ? 0 : -1;
    got += r;
  }
  return 1;
}
static int s_skip(arc_stream *s, unsigned long long n) {
  char buf[4096];
  while (n) {
    unsigned long k = n > sizeof buf ? sizeof buf : (unsigned long)n;
    if (s_full(s, buf, k) != 1) return -1;
    n -= k;
  }
  return 0;
}
static unsigned long long octal(const char *p, int n) {
  if ((unsigned char)p[0] & 0x80) { /* GNU base-256 */
    unsigned long long v = p[0] & 0x7f;
    for (int i = 1; i < n; i++) v = (v << 8) | (unsigned char)p[i];
    return v;
  }
  unsigned long long v = 0;
  int i = 0;
  while (i < n && (p[i] == ' ' || p[i] == 0)) i++;
  for (; i < n && p[i] >= '0' && p[i] <= '7'; i++) v = v * 8 + (p[i] - '0');
  return v;
}
static void field(char *dst, const char *src, int n) { memcpy(dst, src, n); dst[n] = 0; }
static int read_blob(arc_stream *s, unsigned long long size, char **out) {
  if (size > (1u << 24)) return -1;
  char *b = malloc(size + 1);
  if (!b || s_full(s, b, size) != 1) { free(b); return -1; }
  b[size] = 0;
  unsigned long long pad = (512 - size % 512) % 512;
  if (s_skip(s, pad) < 0) { free(b); return -1; }
  *out = b;
  return 0;
}
static void pax_parse(arc_stream *s, char *b, unsigned long long n) {
  char *p = b, *end = b + n;
  while (p < end) {
    char *sp = memchr(p, ' ', end - p);
    if (!sp) break;
    unsigned long len = strtoul(p, 0, 10);
    if (len == 0 || p + len > end) break;
    char *kv = sp + 1, *eq = memchr(kv, '=', p + len - kv);
    if (eq) {
      int vl = (int)(p + len - 1 - (eq + 1));
      if (vl < 0) vl = 0;
      if (eq - kv == 4 && !memcmp(kv, "path", 4) && vl < 4096) { field(s->longname, eq + 1, vl); s->have_longname = 1; }
      else if (eq - kv == 8 && !memcmp(kv, "linkpath", 8) && vl < 4096) { field(s->longlink, eq + 1, vl); s->have_longlink = 1; }
      else if (eq - kv == 4 && !memcmp(kv, "size", 4)) s->pax_size = strtoll(eq + 1, 0, 10);
    }
    p += len;
  }
}

int tar_next(arc_stream *s, tar_entry *e) {
  if (s_skip(s, s->left + s->pad) < 0) return -1;
  s->left = s->pad = 0;
  for (;;) {
    unsigned char h[512];
    int r = s_full(s, h, 512);
    if (r == 0) return 0;
    if (r < 0) return -1;
    int zero = 1;
    for (int i = 0; i < 512; i++) if (h[i]) { zero = 0; break; }
    if (zero) return 0;
    unsigned sum = 0;
    for (int i = 0; i < 512; i++) sum += (i >= 148 && i < 156) ? ' ' : h[i];
    if (sum != octal((char *)h + 148, 8)) return -1;
    char type = h[156];
    unsigned long long size = octal((char *)h + 124, 12);
    if (type == 'L' || type == 'K' || type == 'x' || type == 'g') {
      char *b;
      if (read_blob(s, size, &b) < 0) return -1;
      if (type == 'L') { field(s->longname, b, strnlen(b, 4095)); s->have_longname = 1; }
      else if (type == 'K') { field(s->longlink, b, strnlen(b, 4095)); s->have_longlink = 1; }
      else if (type == 'x') pax_parse(s, b, size);
      free(b);
      continue;
    }
    memset(e, 0, sizeof *e);
    if (s->have_longname) strcpy(e->path, s->longname);
    else if (!memcmp(h + 257, "ustar", 5) && h[345]) {
      char pre[156], nm[101];
      field(pre, (char *)h + 345, strnlen((char *)h + 345, 155));
      field(nm, (char *)h, strnlen((char *)h, 100));
      snprintf(e->path, sizeof e->path, "%s/%s", pre, nm);
    } else field(e->path, (char *)h, strnlen((char *)h, 100));
    if (s->have_longlink) strcpy(e->link, s->longlink);
    else field(e->link, (char *)h + 157, strnlen((char *)h + 157, 100));
    e->mode = octal((char *)h + 100, 8) & 07777;
    e->uid = octal((char *)h + 108, 8);
    e->gid = octal((char *)h + 116, 8);
    e->size = s->pax_size >= 0 ? (unsigned long long)s->pax_size : size;
    e->mtime = octal((char *)h + 136, 12);
    e->type = type ? type : '0';
    e->devmajor = octal((char *)h + 329, 8);
    e->devminor = octal((char *)h + 337, 8);
    field(e->uname, (char *)h + 265, strnlen((char *)h + 265, 31));
    field(e->gname, (char *)h + 297, strnlen((char *)h + 297, 31));
    s->have_longname = s->have_longlink = 0;
    s->pax_size = -1;
    if (e->type == '0' || e->type == '7') { s->left = e->size; s->pad = (512 - e->size % 512) % 512; }
    else { s->left = 0; s->pad = 0; if (e->type != '5' && size) { s->left = size; s->pad = (512 - size % 512) % 512; } }
    return 1;
  }
}
long tar_read(arc_stream *s, void *buf, unsigned long n) {
  if (!s->left) return 0;
  if (n > s->left) n = s->left;
  long r = arc_read(s, buf, n);
  if (r > 0) s->left -= r;
  if (r == 0) return -1; /* truncated */
  return r;
}

/* ---- SHA-256 (FIPS 180-4) ---- */
static const unsigned K256[64] = {
  0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
  0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
  0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
  0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
  0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
  0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
  0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
  0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
static void sha256_block(arc_sha256 *c, const unsigned char *p) {
  unsigned w[64], a, b, cc, d, e, f, g, h;
  for (int i = 0; i < 16; i++) w[i] = (unsigned)p[4 * i] << 24 | p[4 * i + 1] << 16 | p[4 * i + 2] << 8 | p[4 * i + 3];
  for (int i = 16; i < 64; i++) {
    unsigned s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
    unsigned s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  a = c->h[0]; b = c->h[1]; cc = c->h[2]; d = c->h[3]; e = c->h[4]; f = c->h[5]; g = c->h[6]; h = c->h[7];
  for (int i = 0; i < 64; i++) {
    unsigned t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K256[i] + w[i];
    unsigned t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & cc) ^ (b & cc));
    h = g; g = f; f = e; e = d + t1; d = cc; cc = b; b = a; a = t1 + t2;
  }
  c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d; c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += h;
}
void arc_sha256_init(arc_sha256 *c) {
  static const unsigned iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  memcpy(c->h, iv, sizeof iv); c->len = 0; c->n = 0;
}
void arc_sha256_update(arc_sha256 *c, const void *data, unsigned long n) {
  const unsigned char *p = data;
  c->len += n;
  while (n) {
    unsigned k = 64 - c->n;
    if (k > n) k = n;
    memcpy(c->buf + c->n, p, k); c->n += k; p += k; n -= k;
    if (c->n == 64) { sha256_block(c, c->buf); c->n = 0; }
  }
}
void arc_sha256_final(arc_sha256 *c, unsigned char out[32]) {
  unsigned long long bits = c->len * 8;
  unsigned char pad = 0x80, z = 0;
  arc_sha256_update(c, &pad, 1);
  while (c->n != 56) arc_sha256_update(c, &z, 1);
  unsigned char l[8];
  for (int i = 0; i < 8; i++) l[i] = bits >> (56 - 8 * i);
  arc_sha256_update(c, l, 8);
  for (int i = 0; i < 8; i++) { out[4 * i] = c->h[i] >> 24; out[4 * i + 1] = c->h[i] >> 16; out[4 * i + 2] = c->h[i] >> 8; out[4 * i + 3] = c->h[i]; }
}

/* ---- MD5 (RFC 1321) ---- */
static const unsigned KMD5[64] = {
  0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
  0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
  0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
  0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
  0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
  0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
  0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
  0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
static const unsigned char RMD5[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
                                      4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
static void md5_block(arc_md5 *c, const unsigned char *p) {
  unsigned m[16], a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3];
  for (int i = 0; i < 16; i++) m[i] = p[4 * i] | p[4 * i + 1] << 8 | p[4 * i + 2] << 16 | (unsigned)p[4 * i + 3] << 24;
  for (int i = 0; i < 64; i++) {
    unsigned f, g;
    if (i < 16) { f = (b & cc) | (~b & d); g = i; }
    else if (i < 32) { f = (d & b) | (~d & cc); g = (5 * i + 1) % 16; }
    else if (i < 48) { f = b ^ cc ^ d; g = (3 * i + 5) % 16; }
    else { f = cc ^ (b | ~d); g = (7 * i) % 16; }
    unsigned t = d; d = cc; cc = b;
    unsigned x = a + f + KMD5[i] + m[g];
    b = b + ((x << RMD5[i]) | (x >> (32 - RMD5[i])));
    a = t;
  }
  c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d;
}
void arc_md5_init(arc_md5 *c) { c->h[0] = 0x67452301; c->h[1] = 0xefcdab89; c->h[2] = 0x98badcfe; c->h[3] = 0x10325476; c->len = 0; c->n = 0; }
void arc_md5_update(arc_md5 *c, const void *data, unsigned long n) {
  const unsigned char *p = data;
  c->len += n;
  while (n) {
    unsigned k = 64 - c->n;
    if (k > n) k = n;
    memcpy(c->buf + c->n, p, k); c->n += k; p += k; n -= k;
    if (c->n == 64) { md5_block(c, c->buf); c->n = 0; }
  }
}
void arc_md5_final(arc_md5 *c, unsigned char out[16]) {
  unsigned long long bits = c->len * 8;
  unsigned char pad = 0x80, z = 0;
  arc_md5_update(c, &pad, 1);
  while (c->n != 56) arc_md5_update(c, &z, 1);
  unsigned char l[8];
  for (int i = 0; i < 8; i++) l[i] = bits >> (8 * i);
  arc_md5_update(c, l, 8);
  for (int i = 0; i < 4; i++) { out[4 * i] = c->h[i]; out[4 * i + 1] = c->h[i] >> 8; out[4 * i + 2] = c->h[i] >> 16; out[4 * i + 3] = c->h[i] >> 24; }
}

/* ---- SHA-512 (FIPS 180-4) ---- */
static const unsigned long long K512[80] = {
  0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL, 0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL,
  0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL, 0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
  0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL, 0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL,
  0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL, 0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
  0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL, 0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL,
  0x06ca6351e003826fULL, 0x142929670a0e6e70ULL, 0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
  0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL, 0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL,
  0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL, 0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
  0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL, 0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL,
  0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL, 0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
  0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL, 0xca273eceea26619cULL, 0xd186b8c721c0c207ULL,
  0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL, 0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
  0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL, 0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL,
  0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL};
#define R64(x, n) (((x) >> (n)) | ((x) << (64 - (n))))
static void sha512_block(arc_sha512 *c, const unsigned char *p) {
  unsigned long long w[80], v[8];
  for (int i = 0; i < 16; i++) { w[i] = 0; for (int j = 0; j < 8; j++) w[i] = w[i] << 8 | p[8 * i + j]; }
  for (int i = 16; i < 80; i++) {
    unsigned long long s0 = R64(w[i - 15], 1) ^ R64(w[i - 15], 8) ^ (w[i - 15] >> 7);
    unsigned long long s1 = R64(w[i - 2], 19) ^ R64(w[i - 2], 61) ^ (w[i - 2] >> 6);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  memcpy(v, c->h, sizeof v);
  for (int i = 0; i < 80; i++) {
    unsigned long long t1 = v[7] + (R64(v[4], 14) ^ R64(v[4], 18) ^ R64(v[4], 41)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K512[i] + w[i];
    unsigned long long t2 = (R64(v[0], 28) ^ R64(v[0], 34) ^ R64(v[0], 39)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
    memmove(v + 1, v, 7 * sizeof v[0]);
    v[4] += t1; v[0] = t1 + t2;
  }
  for (int i = 0; i < 8; i++) c->h[i] += v[i];
}
void arc_sha512_init(arc_sha512 *c) {
  static const unsigned long long iv[8] = {0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
                                           0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL};
  memcpy(c->h, iv, sizeof iv); c->len = 0; c->n = 0;
}
void arc_sha512_update(arc_sha512 *c, const void *data, unsigned long n) {
  const unsigned char *p = data;
  c->len += n;
  while (n) {
    unsigned k = 128 - c->n;
    if (k > n) k = n;
    memcpy(c->buf + c->n, p, k); c->n += k; p += k; n -= k;
    if (c->n == 128) { sha512_block(c, c->buf); c->n = 0; }
  }
}
void arc_sha512_final(arc_sha512 *c, unsigned char out[64]) {
  unsigned long long bits = c->len * 8;
  unsigned char pad = 0x80, z = 0;
  arc_sha512_update(c, &pad, 1);
  while (c->n != 112) arc_sha512_update(c, &z, 1);
  unsigned char l[16] = {0};
  for (int i = 0; i < 8; i++) l[8 + i] = bits >> (56 - 8 * i);
  arc_sha512_update(c, l, 16);
  for (int i = 0; i < 8; i++) for (int j = 0; j < 8; j++) out[8 * i + j] = c->h[i] >> (56 - 8 * j);
}
