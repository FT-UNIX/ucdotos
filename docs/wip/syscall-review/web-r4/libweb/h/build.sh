#!/bin/bash
H=sysrev-work/web4-a/h; cd sysrev-work/web4-a
F="-g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -Ilibweb -Ilibgfx -Ilibarc -Ilibui -Ilibuconf -Ilibjs"
ls libweb/*.c libgfx/gfx.c libgfx/ttf.c libarc/*.c libjs/*.c | grep -v libweb/font.c | xargs -P2 -I{} sh -c 'o=$(echo {} | tr / _).o; clang '"$F"' -c {} -o '$H'/o/$o' 2>&1 | grep -i error
clang $F -c $H/fontstub.c -o $H/fs.o
clang $F -o $H/h $H/h.c $H/o/*.o $H/fs.o -lm
