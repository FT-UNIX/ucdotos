#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Run the package tools inside UC.OS. Builds an image with the tools, stages
# small uncompressed .deb fixtures and a file: repository into it under
# /pkgtest, boots it under Node and runs libpkg/tests/os/pkg-os.sh there.
#   sh libpkg/tests/os-test.sh [BUILD_DIR]      (default build-pkgos)
# Uncompressed archives are used because the temporary libarc stand-in cannot
# decompress inside UC.OS. Needs what `make` needs, plus Node.
set -eu
top=$(cd "$(dirname "$0")/../.." && pwd)
B=${1:-build-pkgos}
cd "$top"
PROGS="sh cat grep ls mkdir rm cp mv head wc echo true false touch env dpkg dpkg-deb dpkg-query apt apt-get apt-cache"
nice -n 15 make -j2 B="$B" PROGS="$PROGS" >/dev/null
sh "$top/libpkg/tests/build-native.sh" "$top/$B/native" >/dev/null   # for dpkg-deb -f when writing the index
ST=$top/$B/root/pkgtest
mkdir -p "$ST/src" "$ST/repo/pool" "$ST/repo/dists/test/main/binary-amd64"
mk() { # name version depends files...
  n=$1 v=$2 dep=$3; shift 3
  d=$top/$B/fixtures/${n}_$v
  mkdir -p "$d/DEBIAN"
  { printf 'Package: %s\nVersion: %s\nArchitecture: all\nMaintainer: Test <test@example.invalid>\nInstalled-Size: 4\n' "$n" "$v"
    [ -n "$dep" ] && printf 'Depends: %s\n' "$dep"
    printf 'Description: os test package %s\n a fixture.\n' "$n"; } > "$d/DEBIAN/control"
  for f in "$@"; do mkdir -p "$(dirname "$d/$f")"; echo "$n $v" > "$d/$f"; done
  printf '#!/bin/sh\necho "%s postinst $*" >> "$DPKG_ROOT/scripts.log"\n' "$n" > "$d/DEBIAN/postinst"
  chmod 755 "$d/DEBIAN/postinst"
  mkdir -p "$d.b"
  printf '2.0\n' > "$d.b/debian-binary"
  tar --format=ustar --owner=0 --group=0 -cf "$d.b/control.tar" -C "$d/DEBIAN" .
  tar --format=ustar --owner=0 --group=0 --exclude=./DEBIAN -cf "$d.b/data.tar" -C "$d" .
  rm -f "$ST/src/${n}_${v}_all.deb"
  (cd "$d.b" && ar rcD "$ST/src/${n}_${v}_all.deb" debian-binary control.tar data.tar)
}
mk osa 1 "osb" usr/share/osa/file
mk osb 1 "" usr/share/osb/file usr/share/common/b
mk osc 1 "" usr/share/common/c
mk osa 2 "osb" usr/share/osa/file usr/share/osa/new
pk=$ST/repo/dists/test/main/binary-amd64/Packages
: > "$pk"
for deb in "$ST/src/osa_1_all.deb" "$ST/src/osb_1_all.deb" "$ST/src/osc_1_all.deb"; do
  cp "$deb" "$ST/repo/pool/"
  "$top/$B/native/bin/dpkg-deb" -f "$deb" >> "$pk"
  printf 'Filename: pool/%s\nSize: %s\nSHA256: %s\n\n' "$(basename "$deb")" "$(wc -c < "$deb" | tr -d ' ')" "$(sha256sum "$deb" | cut -d' ' -f1)" >> "$pk"
done
{ printf 'Origin: OS test\nSuite: test\nCodename: test\nArchitectures: amd64\nComponents: main\nSHA256:\n'
  printf ' %s %s main/binary-amd64/Packages\n' "$(sha256sum "$pk" | cut -d' ' -f1)" "$(wc -c < "$pk" | tr -d ' ')"; } > "$ST/repo/dists/test/Release"
cp "$top/libpkg/tests/os/pkg-os.sh" "$ST/pkg-os.sh"
tar --format=ustar --owner=0 --group=0 -C "$top/$B/root" -cf "$top/$B/initrd.tar" .
node tools/run.mjs --build="$B" --init=/bin/sh --input='sh /pkgtest/pkg-os.sh\nexit\n' 2>&1 | tee "$top/$B/pkg-os.log" | tail -40
grep -q 'pkg-os-tests: .* 0 failed' "$top/$B/pkg-os.log"
