# Web engine yield variants (saved 2026-12-16)

Unfinished measurements for the web engine pull request (#74). The question is how
`web_yield` in `libweb/dom.c` should let the rest of the system run. Nothing is decided.

## The variants (diffs in `opt-web-yield/`)

The first four apply to the fixed merge 96abff0, which is a tree, not a commit. It was
the web engine review fixes merged onto main as of 2026-12-03. `web_yield` has changed
since then (it is now `yield_now`), so these diffs fit that state and not today's branch.

| File | Change |
|---|---|
| `fxy50.diff` | `WEB_YIELD_MS 50.0` instead of 8.0 |
| `fxsy.diff` | `web_yield` calls `sched_yield`, not a 1 ns `nanosleep`. The kernel's `sched_yield` gives up the slice when it is over. |
| `fxg256.diff` | 256 `getpid()` calls instead of the `nanosleep` |
| `fxh0.diff` | `boot/host.mjs`: waits under 1 ms become one event-loop turn |

The other four apply to a copy of dcdbac5 plus the web fixes as of 2026-12-03. In that
copy, `WEB_YIELD_MS` was set to `1e12`, so it never sleeps but still reads the clock.
The diffs are against that copy.

| File | Change |
|---|---|
| `wfy16.diff` | `WEB_YIELD_MS 16` |
| `wfy32.diff` | `WEB_YIELD_MS 32` |
| `wfy50.diff` | `WEB_YIELD_MS 50` |
| `wfysy.diff` | the `sched_yield` variant |

The scripts are on `wip/opt-size` under `tools/bench/yield/`.

## Results

**Chromium, the PR head e27aed1 against the fix 96abff0, 8 rounds**

The 1 ns yield every 8 ms costs about 27% on `web --bench`:

| Measure | Head | Fix |
|---|---|---|
| 50k divs | 318 ms | 403 ms |
| 10k total | 64.3 ms | 79.7 ms |
| Windowed 10k settle | 300 ms | 1414 ms |
| PageDown | 13.0 ms | 16.3 ms |
| First paint | 112 ms | 65 ms |

The best ratios were 1.437 for cascade and 1.413 for layout. First paint is the one row
the fix makes better. The cause of the cost: a sleep under 4 ms becomes a nested
`setTimeout`, and Chromium clamps that to 4 ms (Node clamps it to 1 ms).

**Chromium, the fix against the four variants, 4 of 8 rounds**

The run was stopped by a memory reap on 2026-12-04. All four variants come out at about
0.80 of the fix.

| Total | Fix | Control | y50 | sy | g256 | h0 |
|---|---|---|---|---|---|---|
| 50k | 406 ms | 423 ms | 325 ms | 322 ms | 323 ms | 324 ms |
| 10k | 82.6 ms | | 66.8 ms | 65.0 ms | 67.8 ms | 64.9 ms |

For settle and PageDown, the control itself moved by up to 20%, so the variants can't be
told apart there. The JS rows and memory changed by no more than 5%.

**Node, 8 rounds, 50k total**

| Build | Time |
|---|---|
| build-wf | 308.8 ms |
| y16 | 279.0 ms |
| y32 | 277.7 ms |
| y50 | 276.9 ms |
| sy | 269.1 ms |
| no sleep | 270.3 ms |
| PR head | 265.6 ms |

**Hostile pages, 31 cases, in Node**

The longest stall was 5,218 ms on the head and 436 ms with the fix. These cases stayed
above 300 ms with the fix:

| Case | Stall |
|---|---|
| 29, split and replace | 436 ms |
| 28, indexOf | 348 ms |
| 19, join | 340 ms |
| 23, sort | 336 ms |

**make test**

It passed on h0 and on sy. One sound check failed once on sy. A further 30 sound rounds
each on fix, sy and h0 gave 0 failures.

## Not done

- Chromium rounds 5 to 8.
- The stall run for each variant, which was reaped.
- The boot and terminal rows.
