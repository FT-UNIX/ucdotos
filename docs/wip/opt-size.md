# Size and speed A/B tools (saved 2026-12-16)

Unfinished measurement tools, based on main at 3e5abe7. Nothing here is decided.

- `tools/bench/ab2.mjs`, `ab3.mjs` and `ab3-table.mjs` run trees against each other in
  alternating A/B order. They have a control side, a load gate and a state file that lets
  a run resume.
- `tools/bench/spawn/` measures spawn: instruction counts, syscall counts, wasm memory,
  `shbench.c` and `wloop.c`. `wloop-c2.c` is the variant from two other copies; both
  copies had the same file.
- `tools/bench/turn/`: a terminal flood test in Node and in Chromium.
- `tools/bench/windows/`: the run plans and build scripts for each measurement window.
  They name local worktrees, so they are records, not tools that run anywhere.
- `tools/bench/yield/`: the scripts for the web engine yield runs and the WASM-fit runs.
  See `opt-web-yield.md` on the branch `wip/opt-web-yield`.
- `tools/size/`: size tools and patches. `bin/kobj.c`, `bin/sockbench.c`, `bin/sockfail.c`.

Left out: build output, `build-tmp/t2` (3.9 MB of raw JSON) and logs.
Paths in the scripts use `${UC_ROOT:-$HOME/uc-os}` (shell) or `process.env.UC_ROOT` (Node).
