#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# OPTIONAL: measure apt inside UC.OS with a full, real Packages index.
#   sh libpkg/tests/os-bigindex.sh PACKAGES_FILE [BUILD_DIR] [PKG...]
# PACKAGES_FILE is an uncompressed Packages index (for example the one
# real-repos.sh leaves under OUTDIR/real-*/debian-amd64/var/lib/apt/lists/).
# It is placed in the image as an already-updated list, and apt-get resolves
# each PKG (simulation only) and prints the solver and memory statistics.
set -eu
top=$(cd "$(dirname "$0")/../.." && pwd)
PK=${1:?usage: os-bigindex.sh PACKAGES_FILE [BUILD_DIR] [PKG...]}
B=${2:-build-pkgos}
shift; [ $# -gt 0 ] && shift
PKGS=${*:-hello git}
cd "$top"
nice -n 15 make -j2 B="$B" PROGS="sh cat dpkg apt apt-get apt-cache" >/dev/null
R=$top/$B/root/big
mkdir -p "$R/etc/apt" "$R/var/lib/apt/lists" "$R/var/lib/dpkg"
echo "deb file:/mirror trixie main" > "$R/etc/apt/sources.list"
cp "$PK" "$R/var/lib/apt/lists/_mirror_dists_trixie_main_binary-amd64_Packages"
: > "$R/var/lib/dpkg/status"
{
  echo 'apt-cache -o Dir=/big -o APT::Solver::Stats=true stats'
  for p in $PKGS; do echo "apt-get -o Dir=/big -o APT::Solver::Stats=true -s install $p"; done
} > "$top/$B/root/big/run.sh"
tar --format=ustar --owner=0 --group=0 -C "$top/$B/root" -cf "$top/$B/initrd.tar" .
node tools/run.mjs --build="$B" --init=/bin/sh --input='sh /big/run.sh\nexit\n' 2>&1 | grep -E '^(index|solver|plan|Total|Memory|[0-9]+ upgraded)' || true
