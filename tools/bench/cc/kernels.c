// SPDX-License-Identifier: GPL-2.0-or-later
/* Kernels for comparing C code generators: clang -O2, clang -O0 and our cc.
 *
 * No kernel calls the C library or makes a system call. Each one is a function that
 * the harness (main.c) calls many times, because a wasm engine swaps optimised code in
 * between calls and never inside a running loop. The result is a checksum that must be
 * the same for every code generator. A clang -O2 run of one kernel takes 5 to 20 ms.
 *
 * The first five are the libc-free kernels of bin/ubench.c, smaller. The others are
 * written the way the system's own code is written: a tokenizer like bin/cc/lex.c,
 * string helpers like lib/string.c, a growing buffer like bin/cc/util.c, and so on.
 *
 * Build with -DV=NAME: every kernel is then NAME_kernel (see kernels.h).
 *
 * -DPROOF selects, in five kernels, a version of the same computation rewritten by hand
 * the way an optimiser would rewrite it (each one says what was done). Compiling that
 * version with cc shows how much of the distance to clang -O2 one missing optimisation
 * explains, without writing the optimisation. The checksums are the same.
 * -DPROOF_INLINE writes the tokenizer's three helper functions as macros. */
#include "kernels.h"

#ifndef V
#define V k
#endif
#define CAT2(a, b) a##_##b
#define CAT(a, b) CAT2(a, b)
#define KERNEL(name) __attribute__((noinline)) unsigned CAT(V, name)(void)

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef long long i64;

/* ---- sieve of Eratosthenes over a byte array ---- */
#define SIEVE_N 2000000
static u8 sieve_buf[SIEVE_N + 1];
KERNEL(sieve) {
  unsigned n = SIEVE_N, count = 0;
#ifdef PROOF
  /* by hand: the first and the last loop unrolled three times, as clang -O2 does (n + 1 = 3 * 666667) */
  for (unsigned i = 0; i <= n; i += 3) { sieve_buf[i] = 1; sieve_buf[i + 1] = 1; sieve_buf[i + 2] = 1; }
#else
  for (unsigned i = 0; i <= n; i++) sieve_buf[i] = 1;
#endif
  sieve_buf[0] = sieve_buf[1] = 0;
  for (unsigned i = 2; i * i <= n; i++)
    if (sieve_buf[i]) for (unsigned j = i * i; j <= n; j += i) sieve_buf[j] = 0;
#ifdef PROOF
  for (unsigned i = 0; i <= n; i += 3) count += sieve_buf[i] + sieve_buf[i + 1] + sieve_buf[i + 2];
#else
  for (unsigned i = 0; i <= n; i++) count += sieve_buf[i];
#endif
  return count;
}

/* ---- quicksort with an insertion sort for short runs ---- */
#define SORT_N 200000
static unsigned sort_buf[SORT_N];
static void isort(unsigned *a, int n) {
  for (int i = 1; i < n; i++) {
    unsigned v = a[i];
    int j = i - 1;
    while (j >= 0 && a[j] > v) { a[j + 1] = a[j]; j--; }
    a[j + 1] = v;
  }
}
static void qsort_u(unsigned *a, int n) {
  while (n > 24) {
    unsigned p = a[n / 2], t;
    int i = 0, j = n - 1;
    for (;;) {
      while (a[i] < p) i++;
      while (a[j] > p) j--;
      if (i >= j) break;
      t = a[i]; a[i] = a[j]; a[j] = t;
      i++; j--;
    }
    if (j + 1 < n - j - 1) { qsort_u(a, j + 1); a += j + 1; n -= j + 1; }
    else { qsort_u(a + j + 1, n - j - 1); n = j + 1; }
  }
  isort(a, n);
}
KERNEL(sort) {
  unsigned x = 12345;
  for (int i = 0; i < SORT_N; i++) { x = x * 1103515245u + 12345u; sort_buf[i] = x; }
  qsort_u(sort_buf, SORT_N);
  return sort_buf[SORT_N / 2] ^ sort_buf[7];
}

/* ---- Mandelbrot set, doubles ---- */
KERNEL(mandel) {
  unsigned inside = 0;
  double acc = 0;
  for (int y = 0; y < 200; y++)
    for (int x = 0; x < 300; x++) {
      double cr = -2.2 + x * (3.2 / 300), ci = -1.2 + y * (2.4 / 200), zr = 0, zi = 0;
      int i = 0;
      while (i < 200 && zr * zr + zi * zi < 4) {
        double t = zr * zr - zi * zi + cr;
        zi = 2 * zr * zi + ci;
        zr = t;
        i++;
      }
      if (i == 200) inside++;
      acc += __builtin_sqrt(zr * zr + zi * zi);
    }
  return inside + (unsigned)acc;
}

/* ---- function calls: naive recursive Fibonacci ---- */
static volatile unsigned fib_n = 30;
#ifdef PROOF
/* by hand: the second call turned into a loop, as clang -O2 does (half the calls) */
__attribute__((noinline)) static unsigned fibr(unsigned n) {
  unsigned acc = 0;
  while (n >= 2) { acc += fibr(n - 1); n -= 2; }
  return acc + n;
}
#else
__attribute__((noinline)) static unsigned fibr(unsigned n) { return n < 2 ? n : fibr(n - 1) + fibr(n - 2); }
#endif
KERNEL(fib) { return fibr(fib_n); }

/* ---- CRC-32 with a table ---- */
#define CRC_N (1u << 21)
static u8 crc_buf[CRC_N];
static unsigned crc_table[256];
static int crc_ready;
KERNEL(crc32) {
  if (!crc_ready) {
    for (unsigned i = 0; i < 256; i++) {
      unsigned c = i;
      for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
      crc_table[i] = c;
    }
    for (unsigned i = 0; i < CRC_N; i++) crc_buf[i] = (u8)(i * 131 + 7);
    crc_ready = 1;
  }
  unsigned c = 0xffffffffu;
  for (int r = 0; r < 2; r++)
    for (unsigned i = 0; i < CRC_N; i++) c = crc_table[(c ^ crc_buf[i]) & 0xff] ^ (c >> 8);
  return ~c;
}

/* ---- a C tokenizer, in the style of bin/cc/lex.c ---- */
static const char tok_sample[] =
  "/* walk the list and count what matches */\n"
  "static int count_matches(struct list *l, const char *name, unsigned flags) {\n"
  "  int n = 0;\n"
  "  for (struct item *it = l->head; it != NULL; it = it->next) {\n"
  "    if ((it->flags & flags) == 0 || it->len < 0x10) continue; // skip\n"
  "    if (!strcmp(it->name, name) && it->refs >= 2) n++;\n"
  "    else if (it->kind == 'x' || it->kind == '\\n') n += it->weight * 3 - 1;\n"
  "    total_bytes += (unsigned long)it->len << 2;\n"
  "    scale = scale * 1.5e-3 + 0.25;\n"
  "  }\n"
  "  printf(\"%d of \\\"%s\\\" found\\n\", n, name);\n"
  "  return n ? n : -1;\n"
  "}\n"
  "\n"
  "#define MAX_ITEMS 4096\n"
  "enum { T_EOF, T_IDENT, T_NUM = 7, T_STR };\n"
  "u32 table[MAX_ITEMS] = {0x9e3779b9u, 0x7f4a7c15u, 1234567, 077, 0};\n";
#define TOK_N (1024 * 1024)
static char tok_text[TOK_N + 1];
static int tok_ready;
enum { TK_EOF, TK_IDENT, TK_NUM, TK_STR, TK_CHAR, TK_PUNCT, TK_KINDS };
static int is_idstart(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$' || c >= 0x80; }
static int is_idchar(int c) { return is_idstart(c) || (c >= '0' && c <= '9'); }
static int is_space(int c) { return c == ' ' || c == '\t' || c == '\f' || c == '\v' || c == '\r'; }
#ifdef PROOF_INLINE
/* by hand: the three helpers as macros, which is what inlining them gives */
#define is_idstart(c) (((c) >= 'a' && (c) <= 'z') || ((c) >= 'A' && (c) <= 'Z') || (c) == '_' || (c) == '$' || (c) >= 0x80)
#define is_idchar(c) (is_idstart(c) || ((c) >= '0' && (c) <= '9'))
#define is_space(c) ((c) == ' ' || (c) == '\t' || (c) == '\f' || (c) == '\v' || (c) == '\r')
#endif
static const char *const tok_puncts[] = {
  "...", "<<=", ">>=", "->", "++", "--", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||",
  "*=", "/=", "%=", "+=", "-=", "&=", "^=", "|=", "##",
};
KERNEL(token) {
  if (!tok_ready) {
    unsigned n = sizeof tok_sample - 1, i = 0;
    while (i + n <= TOK_N) { for (unsigned k = 0; k < n; k++) tok_text[i + k] = tok_sample[k]; i += n; }
    tok_text[i] = 0;
    tok_ready = 1;
  }
  const char *p = tok_text;
  unsigned h = 0, counts[TK_KINDS] = {0};
  int line = 1;
#ifdef PROOF
  /* by hand: every byte is read once into a local and the local is tested, where the
   * loop below reads *p again for each comparison (what removing repeated loads would do) */
  for (;;) {
    int c = *p;
    if (c == '\n') { p++; line++; continue; }
    if (is_space(c)) { p++; continue; }
    if (c == '/') {
      int c1 = p[1];
      if (c1 == '/') { while ((c = *p) && c != '\n') p++; continue; }
      if (c1 == '*') {
        const char *q = p + 2;
        for (;;) {
          int d = *q;
          if (!d) break;
          if (d == '*' && q[1] == '/') { q += 2; break; }
          if (d == '\n') line++;
          q++;
        }
        p = q;
        continue;
      }
    }
    if (!c) break;
    const char *q = p;
    int kind;
    if (c == '"' || c == '\'') {
      int quote = c;
      q++;
      for (;;) {
        int d = *q;
        if (!d || d == quote || d == '\n') break;
        if (d == '\\') { int e = q[1]; if (e && e != '\n') q++; }
        q++;
      }
      if (*q == quote) q++;
      kind = quote == '"' ? TK_STR : TK_CHAR;
    } else if (is_idstart((u8)c)) {
      unsigned ih = 5381;
      int d = (u8)*q;
      while (is_idchar(d)) { ih = ih * 33 + (unsigned)d; q++; d = (u8)*q; }
      h ^= ih;
      kind = TK_IDENT;
    } else if ((c >= '0' && c <= '9') || (c == '.' && q[1] >= '0' && q[1] <= '9')) {
      q++;
      for (;;) {
        int d = *q;
        if ((d == 'e' || d == 'E' || d == 'p' || d == 'P') && (q[1] == '+' || q[1] == '-')) q += 2;
        else if (is_idchar((u8)d) || d == '.') q++;
        else break;
      }
      kind = TK_NUM;
    } else {
      int len = 1;
      for (unsigned i = 0; i < sizeof tok_puncts / sizeof *tok_puncts; i++) {
        const char *s = tok_puncts[i];
        int k = 0, sc;
        while ((sc = s[k]) && sc == q[k]) k++;
        if (!sc) { len = k; break; }
      }
      q += len;
      kind = TK_PUNCT;
    }
    counts[kind]++;
    h = h * 31 + (unsigned)(q - p) + (unsigned)line;
    p = q;
  }
#else
  for (;;) {
    /* whitespace and comments */
    if (*p == '\n') { p++; line++; continue; }
    if (is_space(*p)) { p++; continue; }
    if (p[0] == '/' && p[1] == '/') { while (*p && *p != '\n') p++; continue; }
    if (p[0] == '/' && p[1] == '*') {
      const char *q = p + 2;
      for (;;) {
        if (!*q) break;
        if (q[0] == '*' && q[1] == '/') { q += 2; break; }
        if (*q == '\n') line++;
        q++;
      }
      p = q;
      continue;
    }
    if (!*p) break;
    const char *q = p;
    int kind;
    if (*q == '"' || *q == '\'') {
      char quote = *q++;
      while (*q && *q != quote && *q != '\n') {
        if (*q == '\\' && q[1] && q[1] != '\n') q++;
        q++;
      }
      if (*q == quote) q++;
      kind = quote == '"' ? TK_STR : TK_CHAR;
    } else if (is_idstart((u8)*q)) {
      unsigned ih = 5381;
      while (is_idchar((u8)*q)) { ih = ih * 33 + (u8)*q; q++; }
      h ^= ih;
      kind = TK_IDENT;
    } else if ((*q >= '0' && *q <= '9') || (*q == '.' && q[1] >= '0' && q[1] <= '9')) {
      q++;
      for (;;) {
        if ((*q == 'e' || *q == 'E' || *q == 'p' || *q == 'P') && (q[1] == '+' || q[1] == '-')) q += 2;
        else if (is_idchar((u8)*q) || *q == '.') q++;
        else break;
      }
      kind = TK_NUM;
    } else {
      int len = 1;
      for (unsigned i = 0; i < sizeof tok_puncts / sizeof *tok_puncts; i++) {
        const char *s = tok_puncts[i];
        int k = 0;
        while (s[k] && s[k] == q[k]) k++;
        if (!s[k]) { len = k; break; }
      }
      q += len;
      kind = TK_PUNCT;
    }
    counts[kind]++;
    h = h * 31 + (unsigned)(q - p) + (unsigned)line;
    p = q;
  }
#endif
  return h ^ counts[TK_IDENT] ^ counts[TK_NUM] << 4 ^ counts[TK_STR] << 8 ^ counts[TK_CHAR] << 12 ^ counts[TK_PUNCT] << 16;
}

/* ---- string helpers and a keyword table, in the style of lib/string.c and the shell ---- */
static unsigned my_strlen(const char *s) {
  const char *p = s;
  while (*p) p++;
  return (unsigned)(p - s);
}
static int my_strcmp(const char *a, const char *b) {
  while (*a && *a == *b) { a++; b++; }
  return (u8)*a - (u8)*b;
}
static const char *my_strchr(const char *s, int c) {
  for (;; s++) {
    if (*s == (char)c) return s;
    if (!*s) return 0;
  }
}
static int my_memcmp(const void *a, const void *b, unsigned n) {
  const u8 *x = a, *y = b;
  for (unsigned i = 0; i < n; i++)
    if (x[i] != y[i]) return x[i] - y[i];
  return 0;
}
static const char *const keywords[] = {
  "auto", "break", "case", "char", "const", "continue", "default", "do", "double", "else", "enum",
  "extern", "float", "for", "goto", "if", "inline", "int", "long", "register", "restrict", "return",
  "short", "signed", "sizeof", "static", "struct", "switch", "typedef", "union", "unsigned", "void",
};
#define NKEYWORDS (int)(sizeof keywords / sizeof *keywords)
static int keyword_index(const char *w) {
  for (int i = 0; i < NKEYWORDS; i++)
    if (!my_strcmp(w, keywords[i])) return i;
  return -1;
}
#define STR_N 16384
static char str_text[STR_N + 16];
static int str_ready, str_words;
KERNEL(strscan) {
  if (!str_ready) {
    /* words separated by NUL: half of them keywords, half random letters */
    unsigned x = 99, n = 0;
    while (n + 12 < STR_N) {
      x = x * 1103515245u + 12345u;
      if (x >> 16 & 1) {
        const char *k = keywords[(x >> 20) % NKEYWORDS];
        while (*k) str_text[n++] = *k++;
      } else {
        unsigned len = 2 + (x >> 20) % 8;
        for (unsigned i = 0; i < len; i++) { x = x * 1103515245u + 12345u; str_text[n++] = (char)('a' + (x >> 16) % 26); }
      }
      str_text[n++] = 0;
      str_words++;
    }
    str_ready = 1;
  }
  unsigned acc = 0;
  for (int r = 0; r < 24; r++) {
    const char *p = str_text, *prev = str_text;
    for (int w = 0; w < str_words; w++) {
      unsigned len = my_strlen(p);
      int k = keyword_index(p);
      acc = acc * 3 + len + (unsigned)k;
      if (my_strchr(p, 'a' + r)) acc++;
      if (my_memcmp(p, prev, len < 4 ? len : 4) > 0) acc ^= 0x55;
      prev = p;
      p += len + 1;
    }
  }
  return acc;
}

/* ---- binary tree: insert, find, recursive walk ---- */
struct node { struct node *left, *right; unsigned key; int count; };
#define TREE_N 8192
static struct node tree_pool[TREE_N];
static int tree_used;
static struct node *tree_insert(struct node **root, unsigned key) {
  struct node **pp = root;
  while (*pp) {
    struct node *n = *pp;
    if (key == n->key) { n->count++; return n; }
    pp = key < n->key ? &n->left : &n->right;
  }
  struct node *n = &tree_pool[tree_used++];
  n->left = n->right = 0;
  n->key = key;
  n->count = 1;
  *pp = n;
  return n;
}
static struct node *tree_find(struct node *n, unsigned key) {
  while (n && n->key != key) n = key < n->key ? n->left : n->right;
  return n;
}
static unsigned tree_walk(const struct node *n, unsigned depth) {
  if (!n) return 0;
  return tree_walk(n->left, depth + 1) + n->key % 7 * depth + (unsigned)n->count + tree_walk(n->right, depth + 1);
}
KERNEL(tree) {
  struct node *root = 0;
  unsigned x = 4242, acc = 0;
  tree_used = 0;
  for (int i = 0; i < TREE_N; i++) {
    x = x * 1103515245u + 12345u;
    tree_insert(&root, (x >> 8) % 12000);
  }
  for (int i = 0; i < 150000; i++) {
    x = x * 1103515245u + 12345u;
    struct node *n = tree_find(root, (x >> 8) % 12000);
    if (n) acc += (unsigned)n->count;
  }
  for (int r = 0; r < 16; r++) acc += tree_walk(root, (unsigned)r);
  return acc + (unsigned)tree_used;
}

/* ---- a bytecode interpreter: for (;;) switch (op) ---- */
enum { OP_HALT, OP_PUSH, OP_ADD, OP_SUB, OP_MUL, OP_LT, OP_DUP, OP_DROP, OP_LOAD, OP_STORE, OP_JMP, OP_JZ, OP_AND, OP_XOR, OP_SHR, OP_INC };
static unsigned vm_run(const int *code, unsigned *vars) {
  unsigned stack[32];
  int sp = 0, pc = 0;
  for (;;) {
    int op = code[pc++];
    switch (op) {
    case OP_HALT: return stack[sp - 1];
    case OP_PUSH: stack[sp++] = (unsigned)code[pc++]; break;
    case OP_ADD: sp--; stack[sp - 1] += stack[sp]; break;
    case OP_SUB: sp--; stack[sp - 1] -= stack[sp]; break;
    case OP_MUL: sp--; stack[sp - 1] *= stack[sp]; break;
    case OP_LT: sp--; stack[sp - 1] = (int)stack[sp - 1] < (int)stack[sp]; break;
    case OP_DUP: stack[sp] = stack[sp - 1]; sp++; break;
    case OP_DROP: sp--; break;
    case OP_LOAD: stack[sp++] = vars[code[pc++]]; break;
    case OP_STORE: vars[code[pc++]] = stack[--sp]; break;
    case OP_JMP: pc = code[pc]; break;
    case OP_JZ: { int t = code[pc++]; if (!stack[--sp]) pc = t; break; }
    case OP_AND: sp--; stack[sp - 1] &= stack[sp]; break;
    case OP_XOR: sp--; stack[sp - 1] ^= stack[sp]; break;
    case OP_SHR: sp--; stack[sp - 1] = stack[sp - 1] >> (stack[sp] & 31); break;
    case OP_INC: stack[sp - 1]++; break;
    default: return 0xdead;
    }
  }
}
static const int vm_prog[] = {
  /*  0 */ OP_PUSH, 0, OP_STORE, 0, OP_PUSH, 7, OP_STORE, 1,
  /*  8 */ OP_LOAD, 0, OP_PUSH, 150000, OP_LT, OP_JZ, 43,
  /* 15 */ OP_LOAD, 1, OP_PUSH, 31, OP_MUL, OP_LOAD, 0, OP_ADD,
  /* 23 */ OP_LOAD, 1, OP_PUSH, 3, OP_SHR, OP_XOR, OP_DUP, OP_DROP, OP_STORE, 1,
  /* 33 */ OP_LOAD, 0, OP_INC, OP_STORE, 0,
  /* 38 */ OP_LOAD, 0, OP_PUSH, 0x7fffffff, OP_AND, OP_DROP, OP_JMP, 8,
  /* 46 */ OP_LOAD, 1, OP_HALT,
};
KERNEL(interp) {
  unsigned vars[4] = {0, 0, 0, 0};
  int code[sizeof vm_prog / sizeof *vm_prog];
  for (unsigned i = 0; i < sizeof vm_prog / sizeof *vm_prog; i++) code[i] = vm_prog[i];
  code[14] = 46; /* the exit target, patched as a loader would */
  return vm_run(code, vars) + vars[0];
}

/* ---- 64-bit integers: mixing, signed and unsigned divide, decimal digits ---- */
static unsigned u64_digits(u64 v, char *buf) {
  char tmp[24];
  unsigned n = 0;
#ifdef PROOF
  /* by hand: one divide gives quotient and remainder, as clang -O2 does */
  do { u64 q = v / 10; tmp[n++] = (char)('0' + (v - q * 10)); v = q; } while (v);
#else
  do { tmp[n++] = (char)('0' + v % 10); v /= 10; } while (v);
#endif
  for (unsigned i = 0; i < n; i++) buf[i] = tmp[n - 1 - i];
  return n;
}
KERNEL(int64) {
  u64 h = 0x9e3779b97f4a7c15ULL;
  unsigned acc = 0;
  char buf[24];
  for (int i = 0; i < 1000000; i++) {
    h ^= h >> 31;
    h *= 0xbf58476d1ce4e5b9ULL;
    h += (u64)i;
    h = h << 13 | h >> 51;
    i64 s = (i64)h >> 17;
    acc += (unsigned)(s % 1000003) + (unsigned)(h / 0x10001);
    if ((i & 15) == 0) {
      unsigned n = u64_digits(h, buf);
      acc += n + (u8)buf[n - 1] + (u8)buf[0];
    }
    if (s < 0 && (h & 0xff00) > 0x8000) acc ^= (unsigned)(h >> 33);
  }
  return acc ^ (unsigned)(h >> 40);
}

/* ---- chains of small functions, a growing buffer as in bin/cc/util.c ---- */
struct vbuf { u8 *p; int len, cap; };
static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }
static int clampi(int v, int lo, int hi) { return imax(lo, imin(v, hi)); }
static int iabs(int v) { return v < 0 ? -v : v; }
static void vb_put(struct vbuf *b, int c) { if (b->len < b->cap) b->p[b->len++] = (u8)c; }
static int vb_get(const struct vbuf *b, int i) { return i < b->len ? b->p[i] : 0; }
static unsigned rotl(unsigned x, int k) { return x << k | x >> (32 - k); }
static unsigned mixstep(unsigned x) { return (rotl(x, 5) ^ rotl(x, 13)) + 0x9e3779b9u; }
static u8 calls_store[4096];
KERNEL(calls) {
  struct vbuf b = {calls_store, 0, sizeof calls_store};
  unsigned x = 1, acc = 0;
  for (int r = 0; r < 600; r++) {
    b.len = 0;
    for (int i = 0; i < 4096; i++) {
      x = mixstep(x);
      int v = clampi((int)(x >> 20) - 2048, -1000, 1000);
      vb_put(&b, iabs(v) + imin(i, 255));
    }
    for (int i = 0; i < 4096; i++) acc += (unsigned)(vb_get(&b, i) ^ i);
  }
  return acc ^ x;
}

/* ---- array of structs, every access written as ents[i].field ---- */
struct ent { int x, y, vx, vy; unsigned flags; short hp; u8 kind, pad; };
#define AOS_N 4096
static struct ent ents[AOS_N];
KERNEL(aos) {
  for (int i = 0; i < AOS_N; i++) {
    ents[i].x = i * 37 % 1000;
    ents[i].y = i * 91 % 700;
    ents[i].vx = i % 7 - 3;
    ents[i].vy = i % 5 - 2;
    ents[i].flags = 0;
    ents[i].hp = 100;
    ents[i].kind = (u8)(i & 3);
  }
  unsigned acc = 0;
  for (int step = 0; step < 600; step++)
#ifdef PROOF
    /* by hand: the element address computed once, each field read once and kept in a
     * local (common subexpressions and repeated loads removed) */
    for (int i = 0; i < AOS_N; i++) {
      struct ent *e = &ents[i];
      int x = e->x + e->vx, y = e->y + e->vy;
      unsigned f = e->flags;
      e->x = x;
      e->y = y;
      if (x < 0 || x >= 1000) { e->vx = -e->vx; f |= 1; }
      if (y < 0 || y >= 700) { e->vy = -e->vy; f |= 2; }
      if (e->kind == 2) { int hp = e->hp; if (hp > 0) e->hp = (short)(hp - 1); }
      e->flags = f;
      acc += f;
    }
#else
    for (int i = 0; i < AOS_N; i++) {
      ents[i].x += ents[i].vx;
      ents[i].y += ents[i].vy;
      if (ents[i].x < 0 || ents[i].x >= 1000) { ents[i].vx = -ents[i].vx; ents[i].flags |= 1; }
      if (ents[i].y < 0 || ents[i].y >= 700) { ents[i].vy = -ents[i].vy; ents[i].flags |= 2; }
      if (ents[i].kind == 2 && ents[i].hp > 0) ents[i].hp--;
      acc += ents[i].flags;
    }
#endif
  return acc + (unsigned)ents[100].x + (unsigned)ents[2000].y * 3 + (unsigned)ents[4000].hp;
}

/* ---- pixel blending with clamps: ?: and min/max on every pixel ---- */
#define BL_N 65536
static u32 bl_dst[BL_N], bl_src[BL_N];
static int clamp255(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
KERNEL(blend) {
  unsigned x = 777, acc = 0;
  for (int i = 0; i < BL_N; i++) {
    x = x * 1103515245u + 12345u;
    bl_src[i] = x;
    bl_dst[i] = x * 2654435761u;
  }
  for (int r = 0; r < 6; r++)
    for (int i = 0; i < BL_N; i++) {
      u32 s = bl_src[i], d = bl_dst[i];
      int a = (int)(s >> 24) + r * 8;
      a = a > 255 ? 255 : a;
      int ia = 255 - a;
      int cr = ((int)(s >> 16 & 255) * a + (int)(d >> 16 & 255) * ia + 127) / 255;
      int cg = ((int)(s >> 8 & 255) * a + (int)(d >> 8 & 255) * ia + 127) / 255;
      int cb = ((int)(s & 255) * a + (int)(d & 255) * ia + 127) / 255;
      cr = clamp255(cr + (r & 1 ? 12 : -12));
      cg = clamp255(cg + (i & 1 ? 9 : -9));
      cb = clamp255(cb * 9 / 8);
      int mx = cr > cg ? cr : cg, mn = cr < cg ? cr : cg;
      mx = mx > cb ? mx : cb;
      mn = mn < cb ? mn : cb;
      acc += (unsigned)((cr * 77 + cg * 151 + cb * 28) >> 8) + (unsigned)(mx - mn);
      bl_dst[i] = 0xff000000u | (u32)cr << 16 | (u32)cg << 8 | (u32)cb;
    }
  return acc;
}

/* ---- out-parameters and small local arrays: what forces a variable into memory ---- */
static int parse_uint(const char *s, unsigned *out) {
  unsigned v = 0;
  int n = 0;
  while (s[n] >= '0' && s[n] <= '9') { v = v * 10 + (unsigned)(s[n] - '0'); n++; }
  *out = v;
  return n;
}
static int fmt_uint(char *dst, unsigned v) {
  char tmp[12];
  int n = 0;
  do { tmp[n++] = (char)('0' + v % 10); v /= 10; } while (v);
  for (int i = 0; i < n; i++) dst[i] = tmp[n - 1 - i];
  dst[n] = 0;
  return n;
}
struct pt { int x, y; };
static void pt_add(struct pt *a, const struct pt *b) { a->x += b->x; a->y += b->y; }
static int divmod(int a, int b, int *rem) { *rem = a % b; return a / b; }
KERNEL(outparam) {
  char line[64];
  unsigned acc = 0;
  struct pt sum = {0, 0};
  for (unsigned i = 0; i < 100000; i++) {
    int n = fmt_uint(line, i * 2654435761u >> 7);
    line[n++] = ' ';
    n += fmt_uint(line + n, i);
    unsigned a, b;
    int k = parse_uint(line, &a);
    k += 1 + parse_uint(line + k + 1, &b);
    int rem;
    int q = divmod((int)(a >> 3), (int)(b | 1), &rem);
    struct pt d = {q & 15, rem & 15};
    pt_add(&sum, &d);
    acc += (a ^ b) + (unsigned)k + (unsigned)n;
  }
  return acc + (unsigned)sum.x * 3 + (unsigned)sum.y;
}

/* ---- records: a zeroed struct per item, struct copies of 32 and of 48 bytes ---- */
struct rec { const char *s; int len, kind, line; unsigned hash; int flags, a, b; };
struct wide { int v[12]; };
static struct rec rec_table[1024];
static struct wide wide_a[256], wide_b[256];
KERNEL(records) {
  unsigned x = 5, acc = 0;
  for (int i = 0; i < 256; i++)
    for (int k = 0; k < 12; k++) wide_a[i].v[k] = i * 12 + k;
  for (int i = 0; i < 300000; i++) {
    x = x * 1103515245u + 12345u;
    struct rec r = {0};
    r.len = (int)(x >> 24);
    r.kind = (int)(x >> 16 & 7);
    r.hash = x;
    if (r.kind == 3) r.flags = 1;
    rec_table[x >> 8 & 1023] = r;
    wide_b[i & 255] = wide_a[x >> 20 & 255];
    acc += (unsigned)rec_table[i & 1023].len + (unsigned)rec_table[i & 1023].flags + (unsigned)wide_b[x >> 12 & 255].v[i & 7];
  }
  return acc;
}
