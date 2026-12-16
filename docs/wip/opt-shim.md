# Small copies in the copy shim (saved 2026-12-16)

An unfinished experiment. Copies of up to 64 bytes are done with loads and stores
instead of `memory.copy`, in `boot/host.mjs`.

The working copy was based on 6f121c3, an older line that is not on this remote.
That is why it is saved as diff files on top of main, not as a branch of 6f121c3.

- `opt-shim/host-mjs-working-tree.diff`: the working-tree edit, 45 lines.
- `opt-shim/shim-small-copies.diff`: the same change as it was logged.
- `opt-shim/shimcheck.mjs`: the check script.
