# vi line storage variants (opt-mem build-vm main's vi, build-ve EXACT, build-vn INLINE): vibench, Node then Chromium.
ab3 vi-node main=opt-mem:build-vm,ctl=opt-mem:build-vm,exact=opt-mem:build-ve,inline=opt-mem:build-vn 280 --rounds=16 --max-load=5 --prog=/bin/vibench
ab3 vi-browser main=opt-mem:build-vm,ctl=opt-mem:build-vm,exact=opt-mem:build-ve,inline=opt-mem:build-vn 280 --rounds=16 --max-load=5 --mode=browser --prog=/bin/vibench
