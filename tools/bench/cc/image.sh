#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Put a ccbench program into a UC.OS image of its own, as /bin/ccbench, with a dist/
# folder for tools/browser.mjs. The program is not in bin/, so the Makefile does not know
# it: this script adds it to the staged root and makes the archive again the way the
# Makefile does.
# usage: sh tools/bench/cc/image.sh IMAGE-BUILD-DIR path/to/ccbench
# then:  node tools/run.mjs --build=IMAGE-BUILD-DIR --init=/bin/ccbench --args=--json
#        node tools/browser.mjs --build=IMAGE-BUILD-DIR --query='scale=1&cmdline=init%3D%2Fbin%2Fccbench%20--%20--json' --script=tools/bench/page-log.mjs
set -eu
B=$1; P=$2
cd "$(cd "$(dirname "$0")/../../.." && pwd)"
nice -n 19 make -s B="$B" PROGS="sh" dist
command cp -f "$P" "$B/root/bin/ccbench"
tar --format=ustar --owner=0 --group=0 -C "$B/root" -cf "$B/initrd.tar" .
gzip -9 -n -c "$B/initrd.tar" > "$B/initrd.tar.gz"
command cp -f "$B/initrd.tar" "$B/initrd.tar.gz" "$B/dist/"
echo "image: $B has /bin/ccbench ($(wc -c < "$P") bytes)"
