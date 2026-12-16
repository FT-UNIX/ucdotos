# wbench v2 (read rows, longer socket rows) in Chromium: main twice, file growth fix (fg), external file contents on (mem-ext kernel and host, main's image), growable sockets.
ab3 ext-browser main=opt-mem:build-m,ctl=opt-mem:build-m,fg=opt-mem:build-fg,ext=opt-mem:build-ext,sock=opt-mem:build-s 560 --rounds=16 --max-load=5 --mode=browser --prog=/bin/wbench '--query-ext=scale=1&ext=256'
