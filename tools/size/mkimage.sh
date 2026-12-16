#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Makes a variant of a built image for an experiment, without touching rootfs/:
#   sh tools/size/mkimage.sh build-FROM build-TO [-PATH ...] [PATH=FILE ...]
# -PATH leaves a file out of the image, PATH=FILE puts FILE at PATH. Paths are relative
# to the image root (usr/share/fonts/X.ttf). build-TO must not exist yet.
set -e
from=$1; to=$2; shift 2
[ -e "$to" ] && { echo "$to exists: use a new name" >&2; exit 1; }
mkdir -p "$to"
command cp -r "$from/root" "$to/root"
command cp "$from/kernel.wasm" "$to/kernel.wasm"
for a in "$@"; do
  case "$a" in
    -*) p=${a#-}; [ -f "$to/root/$p" ] || { echo "no such file in the image: $p" >&2; exit 1; }; unlink "$to/root/$p" ;;
    *=*) p=${a%%=*}; mkdir -p "$(dirname "$to/root/$p")"; command cp "${a#*=}" "$to/root/$p" ;;
    *) echo "not understood: $a" >&2; exit 1 ;;
  esac
done
tar --format=ustar --owner=0 --group=0 -C "$to/root" -cf "$to/initrd.tar" .
gzip -9 -n -c "$to/initrd.tar" > "$to/initrd.tar.gz"
mkdir -p "$to/dist"
command cp boot/index.html boot/page.mjs boot/host.mjs boot/keys.mjs "$to/kernel.wasm" "$to/initrd.tar" "$to/initrd.tar.gz" "$to/dist/"
echo "$to: initrd.tar $(stat -c %s "$to/initrd.tar") bytes, initrd.tar.gz $(stat -c %s "$to/initrd.tar.gz") bytes"
