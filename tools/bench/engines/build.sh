#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the primitive modules for tools/bench/engines/prim.mjs with the project's flags.
#   sh tools/bench/engines/build.sh [OUT]        (OUT defaults to build-engines in the tree)
# Writes prim.wasm (with lib/mem.s), prim-u.wasm (with lib/umem.s), prim-nojt.wasm (prim.wasm
# built with -fno-jump-tables: a switch becomes compares, not br_table), callee.wasm, and the
# shim and trampoline bytes taken from boot/host.mjs as shim.wasm and tramp.wasm.
# Also the experimental shims (shims.mjs) and, on Linux, the native helpers specwrap,
# brmiss and ibcost.
# If build-eng/bin/true exists it is copied as true.wasm (a real program to instantiate).
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
out=${1:-$root/build-engines}
mkdir -p "$out"
CC="clang --target=wasm32-unknown-unknown"
CFLAGS="-O2 -ffreestanding -nostdlib -fvisibility=hidden -Wall -Wextra -Wno-unused-parameter"
LDFLAGS="-Wl,--no-entry -Wl,--export-table -Wl,--growable-table -Wl,-z,stack-size=1048576 -Wl,--stack-first -Wl,--fatal-warnings"
$CC $CFLAGS $LDFLAGS -o "$out/prim.wasm" "$here/prim.c" "$root/lib/mem.s"
$CC $CFLAGS $LDFLAGS -o "$out/prim-u.wasm" "$here/prim.c" "$root/lib/umem.s"
$CC $CFLAGS -fno-jump-tables $LDFLAGS -o "$out/prim-nojt.wasm" "$here/prim.c" "$root/lib/mem.s"
$CC $CFLAGS -DCALLEE $LDFLAGS -o "$out/callee.wasm" "$here/prim.c"
node -e '
const fs = require("fs");
const src = fs.readFileSync(process.argv[1] + "/boot/host.mjs", "utf8");
for (const [name, file] of [["SHIM", "shim.wasm"], ["TRAMPOLINE", "tramp.wasm"]]) {
  const m = src.match(new RegExp("const " + name + " = new Uint8Array\\((\\[[\\s\\S]*?\\])\\);"));
  fs.writeFileSync(process.argv[2] + "/" + file, new Uint8Array(eval(m[1])));
}' "$root" "$out"
node "$here/shims.mjs" "$out"
if [ "$(uname -s)" = Linux ]; then
  cc -O2 -Wall -o "$out/specwrap" "$here/specwrap.c"
  cc -O2 -Wall -o "$out/brmiss" "$here/brmiss.c"
  cc -O2 -fno-plt -o "$out/ibcost" "$here/ibcost.c"
fi
if [ -f "$root/build-eng/bin/true" ]; then command cp "$root/build-eng/bin/true" "$out/true.wasm"; fi
command ls -l "$out"
