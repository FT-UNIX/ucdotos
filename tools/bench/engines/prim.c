// SPDX-License-Identifier: GPL-2.0-or-later
/* Primitive costs, one loop per primitive. Built by build.sh with the project's compiler
 * flags into prim.wasm (linked with lib/mem.s, the kernel's memcpy and memset) and
 * prim-u.wasm (linked with lib/umem.s, the libc's). Every loop is a noinline exported
 * function t_NAME(n, ...) that does the primitive n times; measure.mjs calls each many
 * times and divides. Imports come from module "x": measure.mjs binds them to another wasm
 * instance, to the real trampoline, or to JavaScript, depending on the row.
 * -DCALLEE builds callee.wasm instead: the other instance, whose functions only return. */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef long long i64;
#define T(name) __attribute__((export_name(#name), noinline))
#define X(name) __attribute__((import_module("x"), import_name(#name)))
#define NOINLINE __attribute__((noinline))

#ifdef CALLEE
/* the far side of a call into another instance */
T(f2) u32 f2(u32 a, u32 b) { return a * 31 + b; }
T(sys) long sys(int pid, long nr, long a, long b, long c, long d, long e, long f) { return pid + nr; }
T(one) double one(void) { return 1.0; }
T(nop) void nop(void) {}
#else

void *memcpy(void *, const void *, unsigned long);
void *memset(void *, int, unsigned long);

static u32 words[4096];
static u8 bytes[2][8192];
static u8 big[2][8192];

/* ---- plain code: the two engines should agree here ---- */
T(t_loop) u32 t_loop(u32 n) { /* xorshift32: 6 integer operations per iteration */
  u32 x = 2463534242u;
  for (u32 i = 0; i < n; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; }
  return x;
}
T(t_i64) u64 t_i64(u32 n) { /* 64-bit shifts, xor, multiply, rotate */
  u64 x = 88172645463325252ull, s = 0;
  for (u32 i = 0; i < n; i++) {
    x ^= x >> 12; x ^= x << 25; x ^= x >> 27;
    s += x * 0x2545F4914F6CDD1Dull;
    s = (s << 7) | (s >> 57);
  }
  return s;
}
T(t_i64div) u64 t_i64div(u32 n) { /* 64-bit unsigned and signed division */
  u64 x = 88172645463325252ull, s = 0;
  for (u32 i = 0; i < n; i++) { x = x * 6364136223846793005ull + 1442695040888963407ull; s += x / (i | 1) + (u64)((i64)x / (i64)(i + 3)); }
  return s;
}

/* ---- linear memory ---- */
T(t_load32) u32 t_load32(u32 n) { u32 s = 0; for (u32 i = 0; i < n; i++) s += words[i & 4095]; return s; }
T(t_store32) u32 t_store32(u32 n) { for (u32 i = 0; i < n; i++) words[i & 4095] = i; return words[7]; }
T(t_load_chain) u32 t_load_chain(u32 n) { /* each address depends on the value loaded before */
  u32 s = 1; for (u32 i = 0; i < n; i++) s += words[s & 4095] + 1; return s;
}
T(t_byte_copy) u32 t_byte_copy(u32 n) { /* one byte load and one byte store per iteration */
  for (u32 i = 0; i < n; i++) bytes[1][i & 8191] = bytes[0][i & 8191] + 1;
  return bytes[1][5];
}

/* ---- calls inside one instance ---- */
NOINLINE static u32 leaf(u32 a, u32 b) { return a * 31 + b; }
T(t_call) u32 t_call(u32 n) { u32 s = 0; for (u32 i = 0; i < n; i++) s = leaf(s, i); return s; }
NOINLINE static u32 fib(u32 k) { return k < 2 ? k : fib(k - 1) + fib(k - 2); }
T(t_fib) u32 t_fib(u32 n) { u32 s = 0; for (u32 i = 0; i < n; i++) s += fib(15 + (i & 1)); return s; } /* 1973 and 3193 calls in turn */
T(t_fibdeep) u32 t_fibdeep(u32 n) { u32 s = 0; for (u32 i = 0; i < n; i++) s += fib(23 + (i & 1)); return s; } /* 24 frames deep */
NOINLINE static u32 op_a(u32 a, u32 b) { return a + b; }
NOINLINE static u32 op_b(u32 a, u32 b) { return a ^ b; }
NOINLINE static u32 op_c(u32 a, u32 b) { return a * 3 + b; }
NOINLINE static u32 op_d(u32 a, u32 b) { return a - b; }
static u32 (*volatile ops[4])(u32, u32) = {op_a, op_b, op_c, op_d};
T(t_call_indirect) u32 t_call_indirect(u32 n) { /* four targets in turn */
  u32 s = 0; for (u32 i = 0; i < n; i++) s = ops[i & 3](s, i); return s;
}
T(t_call_indirect1) u32 t_call_indirect1(u32 n) { /* always the same target */
  u32 s = 0; for (u32 i = 0; i < n; i++) s = ops[0](s, i); return s;
}

/* ---- calls that leave the instance ---- */
X(f2) u32 x_f2(u32, u32);                                        /* one hop */
X(sys7) long x_sys7(long, long, long, long, long, long, long);   /* the trampoline: two hops */
X(sys8) long x_sys8(int, long, long, long, long, long, long, long); /* its target, called directly */
X(now) double x_now(void);
X(block) void x_block(void);
T(t_import) u32 t_import(u32 n) { u32 s = 0; for (u32 i = 0; i < n; i++) s = x_f2(s, i); return s; }
T(t_sys7) long t_sys7(u32 n) { /* the shape of libc's __syscall6 */
  long s = 0, r;
  for (u32 i = 0; i < n; i++) { while ((r = x_sys7(173, 0, 0, 0, 0, 0, 0)) == -512) x_block(); s += r; }
  return s;
}
/* the same loop with a clock read on every 256th call, as the kernel's time slice check does */
T(t_sys7_clock) long t_sys7_clock(u32 n) {
  long s = 0; double t = 0;
  for (u32 i = 0; i < n; i++) { if (__builtin_expect((i & 255) == 0, 0)) t += x_now(); s += x_sys7(173, 0, 0, 0, 0, 0, 0); }
  return s + (long)t;
}
T(t_sys8) long t_sys8(u32 n) { long s = 0; for (u32 i = 0; i < n; i++) s += x_sys8(1, 173, 0, 0, 0, 0, 0, 0); return s; }
T(t_now) double t_now(u32 n) { double s = 0; for (u32 i = 0; i < n; i++) s += x_now(); return s; }
T(t_block) u32 t_block(u32 n) { for (u32 i = 0; i < n; i++) x_block(); return n; }
/* through the function table, into a function another instance owns (how the kernel calls the copy shim) */
T(t_table_f2) u32 t_table_f2(u32 n, u32 slot) {
  u32 (*f)(u32, u32) = (u32 (*)(u32, u32))slot;
  u32 s = 0; for (u32 i = 0; i < n; i++) s = f(s, i); return s;
}

/* ---- bulk memory inside one memory ---- */
T(t_memcpy) u32 t_memcpy(u32 n, u32 len) { for (u32 i = 0; i < n; i++) memcpy(big[1], big[0], len); return big[1][3]; }
T(t_memset) u32 t_memset(u32 n, u32 len) { for (u32 i = 0; i < n; i++) memset(big[1], (int)i, len); return big[1][3]; }
T(t_memcpy16c) u32 t_memcpy16c(u32 n) { /* length known to the compiler */
  for (u32 i = 0; i < n; i++) { __builtin_memcpy(big[1] + (i & 15), big[0], 16); }
  return big[1][3];
}

/* a copy and a fill written with 8-byte and 1-byte loads and stores, no bulk-memory instruction */
NOINLINE static void *wcopy(void *d, const void *s, unsigned long n) {
  u8 *a = d; const u8 *b = s;
  for (; n >= 8; n -= 8, a += 8, b += 8) { u64 v; __builtin_memcpy(&v, b, 8); __builtin_memcpy(a, &v, 8); }
  for (; n; n--) *a++ = *b++;
  return d;
}
NOINLINE static void *wfill(void *d, int c, unsigned long n) {
  u8 *a = d; u64 v = (u8)c * 0x0101010101010101ull;
  for (; n >= 8; n -= 8, a += 8) __builtin_memcpy(a, &v, 8);
  for (; n; n--) *a++ = (u8)c;
  return d;
}
T(t_wcopy) u32 t_wcopy(u32 n, u32 len) { for (u32 i = 0; i < n; i++) wcopy(big[1], big[0], len); return big[1][3]; }
T(t_wfill) u32 t_wfill(u32 n, u32 len) { for (u32 i = 0; i < n; i++) wfill(big[1], (int)i, len); return big[1][3]; }

/* ---- the copy shim: copies between this memory and another one ---- */
struct shim { void (*in)(u32, u32, u32); void (*out)(u32, u32, u32); u32 (*size)(void); };
static struct shim sh;
T(shim_set) void shim_set(u32 slot) { sh.in = (void (*)(u32, u32, u32))slot; sh.out = (void (*)(u32, u32, u32))(slot + 1); sh.size = (u32 (*)(void))(slot + 2); }
T(t_shim_size) u32 t_shim_size(u32 n) { u32 s = 0; for (u32 i = 0; i < n; i++) s += sh.size(); return s; }
T(t_shim_in) u32 t_shim_in(u32 n, u32 len) { for (u32 i = 0; i < n; i++) sh.in((u32)big[1], 65536, len); return big[1][3]; }
T(t_shim_out) u32 t_shim_out(u32 n, u32 len) { for (u32 i = 0; i < n; i++) sh.out(65536, (u32)big[0], len); return big[1][3]; }
/* kernel/proc.c copy_to_user: ask the size, check the range, copy */
NOINLINE static int copy_to_user(u32 udst, const void *ksrc, u32 len) {
  if ((u64)udst + len > (u64)sh.size() * 65536) return -14;
  sh.out(udst, (u32)ksrc, len);
  return 0;
}
T(t_copy_to_user) u32 t_copy_to_user(u32 n, u32 len) { u32 s = 0; for (u32 i = 0; i < n; i++) s += (u32)copy_to_user(65536, big[0], len); return s; }

/* the same with a shim that checks the range itself (shims.mjs): one call */
struct shim2 { int (*in)(u32, u32, u32); int (*out)(u32, u32, u32); };
static struct shim2 sh2;
T(shim2_set) void shim2_set(u32 slot) { sh2.in = (int (*)(u32, u32, u32))slot; sh2.out = (int (*)(u32, u32, u32))(slot + 1); }
NOINLINE static int copy_to_user2(u32 udst, const void *ksrc, u32 len) { return sh2.out(udst, (u32)ksrc, len); }
T(t_copy_to_user2) u32 t_copy_to_user2(u32 n, u32 len) { u32 s = 0; for (u32 i = 0; i < n; i++) s += (u32)copy_to_user2(65536, big[0], len); return s; }

/* ---- an interpreter: a decoded instruction array, a switch (br_table) in a loop,
 * 64-bit registers kept in memory, guest memory reached with a range check ---- */
enum { I_ADDI, I_ADD, I_SUB, I_XOR, I_AND, I_OR, I_SLLI, I_SRLI, I_MUL, I_LOAD, I_STORE, I_BNE, I_BLT, I_JMP, I_LI, I_SLT, I_NOP, I_HALT };
struct insn { u16 op; u8 rd, rs1, rs2, pad[3]; i64 imm; };
struct cpu { u64 x[32]; u64 pc; };
static struct cpu cpu;
static u8 guest[65536];
#define GUEST_SIZE 65536u
static const struct insn prog[] = {
  /* a checksum loop over guest memory with a store, 10 instructions per iteration */
  {I_LI, 1, 0, 0, {0}, 0},          /* 0: x1 = 0 (index) */
  {I_LI, 2, 0, 0, {0}, 4096},       /* 1: x2 = 4096 (limit) */
  {I_LOAD, 3, 1, 0, {0}, 0},        /* 2: x3 = mem[x1] */
  {I_ADD, 4, 4, 3, {0}, 0},         /* 3: x4 += x3 */
  {I_SLLI, 5, 4, 0, {0}, 3},        /* 4: x5 = x4 << 3 */
  {I_XOR, 4, 4, 5, {0}, 0},         /* 5: x4 ^= x5 */
  {I_SRLI, 5, 4, 0, {0}, 7},        /* 6: x5 = x4 >> 7 */
  {I_ADD, 4, 4, 5, {0}, 0},         /* 7: x4 += x5 */
  {I_STORE, 0, 1, 4, {0}, 8192},    /* 8: mem[x1 + 8192] = x4 */
  {I_ADDI, 1, 1, 0, {0}, 8},        /* 9: x1 += 8 */
  {I_BLT, 0, 1, 2, {0}, -8},        /* 10: if x1 < x2 goto 2 */
  {I_JMP, 0, 0, 0, {0}, -11},       /* 11: goto 0 */
  {I_HALT, 0, 0, 0, {0}, 0},
};
/* runs `budget` guest instructions, then returns: the caller re-enters, as bin/lx does */
NOINLINE static u64 interp(struct cpu *c, u32 budget) {
  u32 pc = (u32)c->pc;
  for (; budget; budget--) {
    const struct insn *in = &prog[pc++];
    switch (in->op) {
    case I_ADDI: c->x[in->rd] = c->x[in->rs1] + (u64)in->imm; break;
    case I_ADD: c->x[in->rd] = c->x[in->rs1] + c->x[in->rs2]; break;
    case I_SUB: c->x[in->rd] = c->x[in->rs1] - c->x[in->rs2]; break;
    case I_XOR: c->x[in->rd] = c->x[in->rs1] ^ c->x[in->rs2]; break;
    case I_AND: c->x[in->rd] = c->x[in->rs1] & c->x[in->rs2]; break;
    case I_OR: c->x[in->rd] = c->x[in->rs1] | c->x[in->rs2]; break;
    case I_SLLI: c->x[in->rd] = c->x[in->rs1] << (in->imm & 63); break;
    case I_SRLI: c->x[in->rd] = c->x[in->rs1] >> (in->imm & 63); break;
    case I_MUL: c->x[in->rd] = c->x[in->rs1] * c->x[in->rs2]; break;
    case I_LOAD: { u64 a = c->x[in->rs1] + (u64)in->imm; if (a > GUEST_SIZE - 8) goto out; u64 v; __builtin_memcpy(&v, guest + (u32)a, 8); c->x[in->rd] = v; break; }
    case I_STORE: { u64 a = c->x[in->rs1] + (u64)in->imm; if (a > GUEST_SIZE - 8) goto out; __builtin_memcpy(guest + (u32)a, &c->x[in->rs2], 8); break; }
    case I_BNE: if (c->x[in->rs1] != c->x[in->rs2]) pc += (u32)in->imm - 1; break;
    case I_BLT: if ((i64)c->x[in->rs1] < (i64)c->x[in->rs2]) pc += (u32)in->imm - 1; break;
    case I_JMP: pc += (u32)in->imm - 1; break;
    case I_LI: c->x[in->rd] = (u64)in->imm; break;
    case I_SLT: c->x[in->rd] = (i64)c->x[in->rs1] < (i64)c->x[in->rs2]; break;
    case I_NOP: break;
    default: goto out;
    }
    c->x[0] = 0;
  }
out:
  c->pc = pc;
  return c->x[4];
}
T(t_interp) u64 t_interp(u32 n) { /* n guest instructions, in slices of 4000 */
  u64 s = 0;
  cpu.pc = 0;
  while (n) { u32 b = n < 4000 ? n : 4000; s += interp(&cpu, b); n -= b; }
  return s;
}
/* the dispatch alone: a switch on a byte stream, registers in locals */
T(t_switch) u32 t_switch(u32 n) {
  static const u8 code[16] = {0, 3, 1, 4, 2, 5, 7, 6, 1, 0, 2, 3, 6, 4, 5, 7};
  u32 a = 1, b = 2;
  for (u32 i = 0; i < n; i++) {
    switch (code[i & 15]) {
    case 0: a += b; break;
    case 1: b ^= a; break;
    case 2: a = a * 5 + 1; break;
    case 3: b += 77; break;
    case 4: a ^= a >> 3; break;
    case 5: b -= a; break;
    case 6: a += 3; break;
    case 7: b = b << 1 | b >> 31; break;
    }
  }
  return a + b;
}
#endif
