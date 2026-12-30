# Font prototype (mem-font, per-glyph reads) in Chromium: terminal as pid 1, fonts_speed scenes. whole twice, per glyph.
export FONT_PAGES=${UC_ROOT:-$HOME/uc-os}/.worktrees/opt-mem/build-font
ab3 font-speed whole=mem-font:../opt-mem/build-font,ctl=mem-font:../opt-mem/build-font,glyph=mem-font:../opt-mem/build-font 560 --rounds=16 --max-load=5 --mode=browser --prog=/bin/term --args= --script=opt-mem/tools/bench/mem/fontspeed.mjs --cmdline-whole=ucos.font=whole --cmdline-ctl=ucos.font=whole
