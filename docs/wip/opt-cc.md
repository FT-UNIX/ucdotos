# Compiler output study (saved 2026-12-16)

Unfinished. Based on main at 980c1d3.

- `tools/bench/cc/`: the kernels and the measure and report scripts.
- `tools/bench/cc/patches/`: 14 candidate patches for `bin/cc`.
- `bin/cc/tests/c/branchless.c`, `loadreuse.c`, `smallfn.c`: test programs.

The study found `cc` output takes about 1.30 times clang -O2's time on 15 kernels.
