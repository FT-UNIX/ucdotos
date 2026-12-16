#!/bin/bash
# buildp.sh OUT "FLAGS"
cd sysrev-work/web4-a
F="$2 -Ilibweb -Ilibgfx -Ilibarc -Ilibui -Ilibuconf"
WEB="libweb/dom.c libweb/html.c libweb/entities.c libweb/css.c libweb/net.c libweb/style.c libweb/image.c libweb/layout.c libweb/paint.c libgfx/gfx.c libgfx/ttf.c libarc/*.c"
cc $F -w -o $1 h/p.c tools/tests/web/stubs.c $WEB -lm
