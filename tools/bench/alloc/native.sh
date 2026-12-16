#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Build abench natively, to compare and to debug:
#   sh tools/bench/alloc/native.sh OUTDIR            the host's own malloc (glibc), 64-bit
#   sh tools/bench/alloc/native.sh OUTDIR NAME ...   our allocators as 32-bit programs:
#        NAME is base (libc/src/malloc.c) or a candidate in libc/alloc/ (bt, tlsf, sc, tlsc)
# Our allocators are compiled with their functions renamed (c_malloc ...) and memory.grow
# replaced by a function that hands out a fixed address range (see bin/abench.c). Needs a
# host compiler with -m32. Set SAN=1 for a build with the undefined-behaviour sanitizer.
set -e
OUT=$1; shift
mkdir -p "$OUT"
OPT="-O2 -g"
[ -n "$SAN" ] && OPT="-O1 -g -fsanitize=undefined -fno-sanitize-recover=undefined"
cc -O2 -o "$OUT/abench-glibc" bin/abench.c
echo "  CC    $OUT/abench-glibc"
for n in "$@"; do
  src=libc/alloc/$n.c; [ "$n" = base ] && src=libc/src/malloc.c
  cc -m32 $OPT -no-pie -fno-builtin -Dmalloc=c_malloc -Dfree=c_free -Dcalloc=c_calloc -Drealloc=c_realloc \
     '-D__builtin_wasm_memory_grow(m,n)=native_grow(n)' '-D__builtin_wasm_memory_size(m)=native_size()' \
     -include tools/bench/alloc/native.h -c -o "$OUT/alloc-$n.o" "$src"
  cc -m32 $OPT -no-pie -DALLOC_NATIVE -Wl,--defsym=__heap_base=0x40000010 -o "$OUT/abench-$n" bin/abench.c "$OUT/alloc-$n.o"
  echo "  CC    $OUT/abench-$n"
done
