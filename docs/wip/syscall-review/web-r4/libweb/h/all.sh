#!/bin/bash
set -x
cd sysrev-work/web4-a
A="-g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined"
WEB="libweb/dom.c libweb/html.c libweb/entities.c libweb/css.c libweb/net.c libweb/style.c libweb/image.c libweb/layout.c libweb/paint.c libgfx/gfx.c libgfx/ttf.c libarc/*.c"
I="-Ilibweb -Ilibgfx -Ilibarc -Ilibui -Ilibuconf"
clang -O2 -g $I -w -o h/p h/p.c tools/tests/web/stubs.c $WEB -lm
clang $A $I -w -o h/pa h/p.c tools/tests/web/stubs.c $WEB -lm
clang $A $I -w -o h/tf h/tf.c tools/tests/web/stubs.c $WEB -lm
bash h/build.sh
ls -la h/
