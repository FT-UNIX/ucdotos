# WASM-fit measurement program (saved 2026-12-16)

`bin/wfit.c`, unfinished, on main 28d5f5c.

Its rows:
- sleeps and `sched_yield`;
- `getppid`, a clock step and a pipe round trip;
- spawn from the image and from /tmp;
- `seq` into a pipe;
- `strlen`, `memchr` and malloc churn.

`wfit stall MS COUNT` holds the CPU for MS milliseconds, COUNT times.

Results on 2026-12-04:
- Any sleep under 4 ms takes 4.2 ms in Chromium and 1.13 ms in Node.
- `sched_yield` does nothing.
- 1 ms of work between system calls holds the Chromium screen for 372 to 501 ms.
