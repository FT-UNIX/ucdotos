// SPDX-License-Identifier: GPL-2.0-or-later
/* The list of kernels in kernels.c, for the harness (main.c).
 * kernels.c is compiled once per code generator with -DV=NAME: every kernel is then
 * the function NAME_kernel, so all the variants link into one program and run in turn. */
#ifndef KERNELS_H
#define KERNELS_H

/* X(name, what it is, a): a is passed through */
#define KERNELS(X, a) \
  X(sieve,    "sieve of Eratosthenes, byte array (ubench)", a) \
  X(sort,     "quicksort and insertion sort, 200K ints (ubench)", a) \
  X(mandel,   "Mandelbrot 300x200, doubles (ubench)", a) \
  X(fib,      "recursive fib(30) (ubench)", a) \
  X(crc32,    "CRC-32, table, 4 MiB (ubench)", a) \
  X(token,    "C tokenizer over 1 MiB of text", a) \
  X(strscan,  "strlen, strcmp, strchr, keyword lookup", a) \
  X(tree,     "binary tree insert, find and walk, structs", a) \
  X(interp,   "switch-driven bytecode interpreter", a) \
  X(int64,    "64-bit mixing, divide, decimal digits", a) \
  X(calls,    "chains of small functions", a) \
  X(aos,      "array of structs, indexed field access", a) \
  X(blend,    "pixel blend with clamps (?: and min/max)", a) \
  X(outparam, "out-parameters and small local arrays", a) \
  X(records,  "zeroed struct per item, 32 and 48 byte copies", a)

#endif
