#!/bin/bash
H=sysrev-work/web4-a/h; cd sysrev-work/web4-a
F="-g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -Ilibweb -Ilibgfx -Ilibarc -Ilibui -Ilibuconf -Ilibjs"
clang $F -o $2 $1 $H/o/*.o $H/fs.o -lm
