# Kernel memory variants, speed: wbench (file growth, appends, sockets). main twice, EXACT file growth, growable sockets.
ab3 wb-node main=opt-mem:build-m,ctl=opt-mem:build-m,exact=opt-mem:build-x,sock=opt-mem:build-s 280 --rounds=16 --max-load=5 --prog=/bin/wbench
ab3 wb-browser main=opt-mem:build-m,ctl=opt-mem:build-m,exact=opt-mem:build-x,sock=opt-mem:build-s 280 --rounds=16 --max-load=5 --mode=browser --prog=/bin/wbench
