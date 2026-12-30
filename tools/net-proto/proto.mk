# SPDX-License-Identifier: GPL-2.0-or-later
# Network study prototype build (docs/NETWORK-ACCESS.md). Separate from the default build:
# the Makefile, kernel, libc and programs are not changed.
#
#   make B=build-NAME PROGS="sh echo cat ls" dist      # the default build first
#   make -f tools/net-proto/proto.mk B=build-NAME      # then this
#
# Outputs under $(B)/net/:
#   bin/netproto   the test program (tools/net-proto/netproto.c)
#   initrd.tar     the default image plus /bin/netproto
#   dist/          a web folder: the default page files, boot/net-proto/, and the copy-shim
#                  encoder from boot/worker-proto/wasm.mjs that the extension imports
B       ?= build
P       := $(B)/net
WASMCC  := clang --target=wasm32-unknown-unknown
UCFLAGS := -O2 -ffreestanding -nostdlib -fvisibility=hidden -Wall -Wextra -Wno-unused-parameter -Ilibc/include
LDBASE  := -Wl,--entry=_start -Wl,-z,stack-size=1048576 -Wl,--stack-first -Wl,--fatal-warnings

all: $(P)/dist/index.html

$(P)/bin/netproto: tools/net-proto/netproto.c $(B)/libc.a
	@mkdir -p $(dir $@)
	@echo "  LINK  netproto"
	@$(WASMCC) $(UCFLAGS) $(LDBASE) -o $@ $(B)/obj/crt0_2.o $< $(B)/libc.a

$(P)/initrd.tar: $(P)/bin/netproto $(B)/initrd.tar
	@mkdir -p $(P)/root/bin
	@cp -r $(B)/root/. $(P)/root/
	@cp $(P)/bin/netproto $(P)/root/bin/
	@echo "  TAR   $@"
	@tar --format=ustar --owner=0 --group=0 -C $(P)/root -cf $@ .

$(P)/dist/index.html: $(P)/initrd.tar $(B)/kernel.wasm $(wildcard boot/*.mjs boot/*.html boot/net-proto/*)
	@mkdir -p $(P)/dist/net-proto $(P)/dist/worker-proto
	@cp boot/index.html boot/page.mjs boot/host.mjs boot/keys.mjs $(B)/kernel.wasm $(P)/initrd.tar $(P)/dist/
	@cp boot/worker-proto/wasm.mjs $(P)/dist/worker-proto/
	@cp boot/net-proto/* $(P)/dist/net-proto/
	@echo "  DIST  $(P)/dist"

.PHONY: all
