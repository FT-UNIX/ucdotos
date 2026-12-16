# the development stream's file growth fix (file-grow/build-fg, copied to opt-mem/build-fg with wbench added): main twice, fg, EXACT.
ab3 fg-browser main=opt-mem:build-m,ctl=opt-mem:build-m,fg=opt-mem:build-fg,exact=opt-mem:build-x 560 --rounds=16 --max-load=5 --mode=browser --prog=/bin/wbench
