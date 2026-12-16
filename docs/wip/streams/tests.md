# tests: vi, htop, fetch, sysbench suites in the repo; make test-all; CI workflow proposal

- **Branch / worktree:** `test/suites-and-ci` in `.worktrees/tests`
- **Owner:** agent finished; the development stream verified
- **State:** verified
- **Updated:** 2026-11-26 07:05
- **Next step:** commit (GIT.md R-003); doc conflicts at rebase
- **Waiting on:** owner: QUESTIONS 7 and 8

## Done so far
- `make B=build test-all`: 18 ok, 0 failed, 2 skipped (wm, doom) on the development stream's fresh build
- shot.mjs and browser.mjs now exit with the script's status
- fixed sleeps replaced by polling in the in-OS scripts

## Needs from others
- test-all still skips the wm suite with a note about PR 2, which has merged: one-line change pending

## Assumptions and questions for the owners
- Turn CI on (QUESTIONS 8); ktest timing check (7)

## Log
### 2026-11-26 07:05
Tracking file created from the agent's report and the development stream's verification.
