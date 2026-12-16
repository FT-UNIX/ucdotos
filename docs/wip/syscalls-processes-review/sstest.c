#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
typedef uint8_t u8; typedef uint32_t u32; typedef uint64_t u64; typedef int64_t s64;
static int leb(const u8 *b, u32 n, u32 *i, u32 *v) { /* unsigned LEB128, 32 bits */
  u32 r = 0;
  for (int sh = 0; sh < 35; sh += 7) {
    if (*i >= n) return -1;
    u8 c = b[(*i)++];
    r |= (u32)(c & 0x7f) << sh;
    if (!(c & 0x80)) { *v = r; return 0; }
  }
  return -1;
}
static int sleb(const u8 *b, u32 n, u32 *i, s64 *v) { /* signed LEB128, up to 64 bits */
  u64 r = 0;
  int sh = 0;
  u8 c;
  do {
    if (*i >= n || sh > 63) return -1;
    c = b[(*i)++];
    r |= (u64)(c & 0x7f) << sh;
    sh += 7;
  } while (c & 0x80);
  if (sh < 64 && (c & 0x40)) r |= ~0ull << sh;
  *v = (s64)r;
  return 0;
}
static int skip(u32 *i, u32 n, u32 len) { if (len > n - *i) return -1; *i += len; return 0; }
static int skip_name(const u8 *b, u32 n, u32 *i) { u32 l; return leb(b, n, i, &l) || skip(i, n, l); }
/* A constant expression. Sets *val for i32.const; any other form leaves *is_i32 at 0. */
static int const_expr(const u8 *b, u32 n, u32 *i, s64 *val, int *is_i32) {
  *is_i32 = 0;
  for (int first = 1;; first = 0) {
    if (*i >= n) return -1;
    u8 op = b[(*i)++];
    u32 u;
    s64 s;
    if (op == 0x0b) return 0;                                     /* end */
    if (op == 0x41) { if (sleb(b, n, i, &s)) return -1; if (first) { *val = s; *is_i32 = 1; } else *is_i32 = 0; }
    else if (op == 0x42) { if (sleb(b, n, i, &s)) return -1; *is_i32 = 0; }   /* i64.const */
    else if (op == 0x43) { if (skip(i, n, 4)) return -1; *is_i32 = 0; }     /* f32.const */
    else if (op == 0x44) { if (skip(i, n, 8)) return -1; *is_i32 = 0; }     /* f64.const */
    else if (op == 0x23 || op == 0xd2) { if (leb(b, n, i, &u)) return -1; *is_i32 = 0; } /* global.get, ref.func */
    else if (op == 0xd0) { if (skip(i, n, 1)) return -1; *is_i32 = 0; }     /* ref.null */
    else return -1;                                               /* anything else: give up */
  }
}
static u32 stack_size(const u8 *b, u32 n) {
  if (!b || n < 8 || memcmp(b, "\0asm", 4)) return 0;
  u32 i = 8, nimp = 0, globals = 0, sp_index = 0;
  u64 data_low = ~0ull;
  int have_globals = 0, sp_exported = 0;
  while (i < n) {
    u8 id = b[i++];
    u32 len;
    if (leb(b, n, &i, &len) || len > n - i) return 0;
    u32 end = i + len, cnt, j = i;
    if (id == 2 || id == 6 || id == 7 || id == 11) { if (leb(b, end, &j, &cnt)) return 0; }
    if (id == 2) { /* imports: count the imported globals, which come first in the index space */
      for (u32 k = 0; k < cnt; k++) {
        u32 v;
        if (skip_name(b, end, &j) || skip_name(b, end, &j) || j >= end) return 0;
        u8 kind = b[j++];
        if (kind == 0 || kind == 4) { if (kind == 4 && skip(&j, end, 1)) return 0; if (leb(b, end, &j, &v)) return 0; }
        else if (kind == 1 || kind == 2) {
          u32 flags;
          if (kind == 1 && skip(&j, end, 1)) return 0;
          if (leb(b, end, &j, &flags) || leb(b, end, &j, &v) || ((flags & 1) && leb(b, end, &j, &v))) return 0;
        } else if (kind == 3) { if (skip(&j, end, 2)) return 0; nimp++; }
        else return 0;
      }
    } else if (id == 6) { globals = i; have_globals = 1; } /* from the count */
    else if (id == 7) { /* exports: __stack_pointer by name, when the program exports it */
      for (u32 k = 0; k < cnt; k++) {
        u32 l, idx;
        if (leb(b, end, &j, &l) || l > end - j) return 0;
        int is_sp = l == 15 && !memcmp(b + j, "__stack_pointer", 15);
        j += l;
        if (j >= end) return 0;
        u8 kind = b[j++];
        if (leb(b, end, &j, &idx)) return 0;
        if (is_sp && kind == 3) { sp_index = idx; sp_exported = 1; }
      }
    } else if (id == 11) { /* data: the lowest address an active segment writes */
      for (u32 k = 0; k < cnt; k++) {
        u32 flags, mem, sz;
        s64 off;
        int is_i32;
        if (leb(b, end, &j, &flags)) return 0;
        if (flags == 1) { if (leb(b, end, &j, &sz) || skip(&j, end, sz)) return 0; continue; } /* passive */
        if (flags == 2 && leb(b, end, &j, &mem)) return 0;
        if (flags > 2 || const_expr(b, end, &j, &off, &is_i32) || !is_i32) return 0;
        if ((u32)off < data_low) data_low = (u32)off;
        if (leb(b, end, &j, &sz) || skip(&j, end, sz)) return 0;
      }
    }
    i = end;
  }
  /* the stack pointer: the exported one, else the first global the module defines (the
   * linkers put it there: wasm-ld, and bin/ld/ld.c by construction) */
  if (!have_globals) return 0;
  if (!sp_exported) sp_index = nimp;
  else if (sp_index < nimp) return 0; /* imported: its value is not in the binary */
  u32 j = globals, cnt;
  if (leb(b, n, &j, &cnt) || sp_index - nimp >= cnt) return 0;
  for (u32 k = 0;; k++) {
    if (j + 2 > n) return 0;
    u8 type = b[j], mut = b[j + 1];
    j += 2;
    s64 v = 0;
    int is_i32;
    if (const_expr(b, n, &j, &v, &is_i32)) return 0;
    if (k < sp_index - nimp) continue;
    if (type != 0x7f || mut != 1 || !is_i32 || v <= 0 || (v & 15)) return 0;
    if (data_low != ~0ull && data_low < (u64)v) return 0; /* data below the stack top: not stack-first */
    return (u32)v;
  }
}

int main(int c, char **v){ for (int k=1;k<c;k++){FILE*f=fopen(v[k],"rb"); fseek(f,0,2); long n=ftell(f); rewind(f); u8*b=malloc(n); fread(b,1,n,f); fclose(f); printf("%u %s\n", stack_size(b,n), v[k]);} }
