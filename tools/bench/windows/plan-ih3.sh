# Held boot image fix (img-hold, the development stream) in Chromium: build-ih-old twice, build-ih. First frame, frame gap, heap backing, Pss.
ab3 ih3-boot old=img-hold:build-ih-old,ctl=img-hold:build-ih-old,ih=img-hold:build-ih 560 --rounds=16 --max-load=5 --mode=browser --prog= --script=opt-mem/tools/bench/mem/imghold.mjs '--query=scale=1'
