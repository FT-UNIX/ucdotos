#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Experiment for the size study: links the small single-file tools into ONE program
# ("multi-call", the libc linked once) to measure what that would save. Nothing in the
# tree changes: each tool is compiled with -Dmain=NAME_main and a generated main picks the
# tool by argv[0] (or by its first argument).
#   sh tools/size/multicall.sh build-FROM build-multi [extra compiler flags]
set -e
from=$1; out=$2; shift 2
tools="cat clear cp date echo env false grep head hexdump kill ls man mkdir mv ps pwd rm rmdir seq sleep sort tail tee touch true uname uniq wc which yes"
CC="clang --target=wasm32-unknown-unknown"
CF="${*:--O2} -ffreestanding -nostdlib -fvisibility=hidden -Wall -Wextra -Wno-unused-parameter -Ilibc/include -Ilibgfx -Ilibui"
mkdir -p "$out/obj"
d="$out/dispatch.c"
echo '#include <string.h>' > "$d"
objs=""
for t in $tools; do
  $CC $CF -Dmain=${t}_main -c -o "$out/obj/$t.o" bin/$t.c
  objs="$objs $out/obj/$t.o"
  if grep -q '^int main(void)' bin/$t.c; then echo "int ${t}_main(void);" >> "$d"; else echo "int ${t}_main(int, char **);" >> "$d"; fi
done
{
  echo 'int main(int argc, char **argv) {'
  echo '  const char *n = argc ? argv[0] : "", *s = strrchr(n, 47);'
  echo '  if (s) n = s + 1;'
  echo '  if (!strcmp(n, "coreutils") && argc > 1) { argv++; argc--; n = argv[0]; }'
  for t in $tools; do
    if grep -q '^int main(void)' bin/$t.c; then echo "  if (!strcmp(n, \"$t\")) return ${t}_main();"; else echo "  if (!strcmp(n, \"$t\")) return ${t}_main(argc, argv);"; fi
  done
  echo '  return 127;'
  echo '}'
} >> "$d"
$CC $CF -Wl,--entry=_start -Wl,-z,stack-size=1048576 -Wl,--stack-first -Wl,--fatal-warnings -o "$out/coreutils" "$from/obj/crt0_2.o" "$d" $objs "$from/libc.a"
sum=0; for t in $tools; do sum=$((sum + $(stat -c %s "$from/root/bin/$t"))); done
echo "31 tools as separate programs: $sum bytes; as one program: $(stat -c %s "$out/coreutils") bytes"
