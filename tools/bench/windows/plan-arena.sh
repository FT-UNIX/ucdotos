# wbench v2 in Chromium: main twice, file growth fix, arena prototype (mem-arena kernel and host, main's image), external files (mem-ext).
ab3 arena-browser main=opt-mem:build-m,ctl=opt-mem:build-m,fg=opt-mem:build-fg,arena=opt-mem:build-arena,ext=opt-mem:build-ext 560 --rounds=16 --max-load=5 --mode=browser --prog=/bin/wbench '--query-arena=scale=1&arena=256' '--query-ext=scale=1&ext=256'
