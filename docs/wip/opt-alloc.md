# Allocator candidates (saved 2026-12-16)

Unfinished. Based on main at 3e5abe7.

- `Makefile`: a `MALLOC=NAME` switch.
- `libc/alloc/`: the candidates. They are bt, sc, tlsc, tlsc8, tlsf, tlsf8, basehooks and
  basestep, plus trace and the shared headers.
- `bin/abench.c`.
- `tools/bench/alloc/`: the README and the record, replay, time and memory scripts.
  `results/` holds the measured results as text.

Left out: the allocation traces (65 MB). The record scripts can make them again.
