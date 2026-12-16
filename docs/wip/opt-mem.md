# Memory measurements and web engine drivers (saved 2026-12-16)

Unfinished. Based on b46a945.

- Tracked edits are measurement variants behind `#ifdef`:
  - vi lines, inline or exact (`bin/vi/vi.c`);
  - `KHEAP_TAIL` and `KHEAP_INPLACE` (`kernel/klib.c`);
  - socket buffer growth (`kernel/sock.c`);
  - a hook in `kernel/vfs.c`.
- `bin/vibench.c`, `bin/wbench.c`.
- `tools/bench/mem/` holds:
  - the drivers for the web engine pull request: `web74.mjs`, `ab74.mjs`,
    `h74/hostile.mjs`, `imghold.mjs`, `tband.mjs`;
  - the boot, font, pixel, buffer and session probes;
  - the `.diff` and `.patch` files of the variants measured.

Left out: `build-tmp`, 8.4 MB of screenshots and JSON.
