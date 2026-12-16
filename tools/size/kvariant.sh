#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Builds a variant of the kernel from a private copy of its sources, for an experiment,
# and puts it beside an existing image. The tree's kernel/ is not touched.
#   sh tools/size/kvariant.sh build-FROM build-TO 'sed expression for kernel/sock.c' ...
# Each further argument is FILE:SED (FILE relative to kernel/), or FILE=REPLACEMENT_FILE.
set -e
from=$1; to=$2; shift 2
[ -e "$to" ] && { echo "$to exists: use a new name" >&2; exit 1; }
mkdir -p "$to/src"
command cp -r kernel lib abi "$to/src/"
for a in "$@"; do
  case "$a" in
    *=*) command cp "${a#*=}" "$to/src/kernel/${a%%=*}" ;;
    *:*) f=${a%%:*}; sed -i "${a#*:}" "$to/src/kernel/$f" ;;
  esac
done
( cd "$to/src" && clang --target=wasm32-unknown-unknown -O2 -ffreestanding -nostdlib -fvisibility=hidden -Wall -Wextra -Wno-unused-parameter \
    -Wl,--no-entry -Wl,--export-table -Wl,--growable-table -Wl,-z,stack-size=262144 -Wl,--stack-first -o ../kernel.wasm kernel/*.c lib/string.c lib/fmt.c lib/mem.s )
command cp "$from/initrd.tar" "$to/initrd.tar"
command cp -r "$from/root" "$to/root"
mkdir -p "$to/dist"
command cp boot/index.html boot/page.mjs boot/host.mjs boot/keys.mjs "$to/kernel.wasm" "$to/initrd.tar" "$to/dist/"
( diff -u kernel "$to/src/kernel" || true ) > "$to/kernel.diff"
echo "$to: kernel.wasm $(stat -c %s "$to/kernel.wasm") bytes; diff against the tree in $to/kernel.diff ($(grep -c '^[+-][^+-]' "$to/kernel.diff") changed lines)"
