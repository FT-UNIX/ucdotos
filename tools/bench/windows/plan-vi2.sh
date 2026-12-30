# vi INLINE2 (edit copies get a separate block with room): vibench, Node then Chromium. main twice, INLINE, INLINE2.
ab3 vi2-node main=opt-mem:build-vm,ctl=opt-mem:build-vm,inline=opt-mem:build-vn,inline2=opt-mem:build-vn2 280 --rounds=16 --max-load=5 --prog=/bin/vibench
ab3 vi2-browser main=opt-mem:build-vm,ctl=opt-mem:build-vm,inline=opt-mem:build-vn,inline2=opt-mem:build-vn2 280 --rounds=16 --max-load=5 --mode=browser --prog=/bin/vibench
