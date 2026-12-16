# Recycled memories (mem-pool, handed over by the memory research stream): sysbench spawn rows in Chromium.
# main twice (control), main's link with the prototype host (base: slots cleared, no pool), pool plus malloc change.
ab3 pool-browser main=opt-mem:build-m,ctl=opt-mem:build-m,base=mem-pool:build-pool-base,pool=mem-pool:build-pool-mfix 560 --rounds=16 --max-load=5 --mode=browser --prog=/bin/sysbench "--args=--json --only spawn_wait,spawn_sh"
