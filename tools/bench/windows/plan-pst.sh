# Pool with smaller stacks in Chromium: main twice, pool 1 MiB (mfix), pool 256 KiB. sysbench spawn rows.
ab3 pst-browser main=opt-mem:build-m,ctl=opt-mem:build-m,pool1m=mem-pool:build-pool-mfix,pool256=mem-pool:build-pool-st256 560 --rounds=16 --max-load=5 --mode=browser --prog=/bin/sysbench "--args=--json --only spawn_wait,spawn_sh"
