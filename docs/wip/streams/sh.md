# sh: close the gaps in /bin/sh for make recipes and Debian maintainer scripts, plus job control

- **Branch / worktree:** pull request #15 (applied by the development stream); follow-up as working-tree edits in `.worktrees/sh-main2` (detached at main 3e5abe7; the PR change is staged there; the old `.worktrees/sh` is superseded). The follow-up as one patch: `.worktrees/sh-main2/build-scratch/sh-followup.patch`.
- **Owner:** agent of the development stream
- **State:** follow-up ready for review (nothing committed)
- **Updated:** 2026-11-26 10:05
- **Next step:** the development stream hands the follow-up over as a commit on PR #15
- **Waiting on:** nothing; umask-effect (1 case) needs the kernel umask call and file modes from the file-system stream

## Done so far
- Conformance cases: `tools/tests/sh-posix.cases` (855 cases: 793 of mine, 62 from the make survey), generator and runner `tools/tests/sh-posix.mjs`, generated `rootfs/usr/share/tests/sh-posix.sh` (runs in UC.OS without any reference shell). Reference shell: host bash 5.3 started as `sh` (POSIX mode), because dash is not installed; 26 cases carry an override with the reason (dash's or POSIX's value where bash differs).
- Score on the 793 own cases: original shell 618, now 783. On all 855: now 845 on main and 845 on the fork kernel. The 10 left: 6 umask (the kernel has no umask call yet), 3 last-pipeline-stage cases (owner choice, below), 1 backslash at the very end of a -c string (`sh -c 'echo end\'`; not done).
- make survey (their script unchanged, in my private image): 62/63 on a clean image (`tr` missing), 63/63 with `tr` compiled from the tools worktree. The five shell failures they reported all pass.
- sh-tests.sh 238/238 on main and on the fork copy (one check changed: "exec is refused" is now "exec replaces the shell"). libctest 290/0, ktest 109/0 (main), desktop screenshots fine, interactive.mjs 33/33 on main; on the fork copy 32/33, the failing check ("narrow window: fewer columns, more rows", 9 vs 9 lines of ls /bin) fails the same way with the fork stream's own shell, so it comes from that image (more programs in /bin), not from the shell; welcome.mjs 2/2 (main and fork), line editor host test 42/0.
- Job control (owner decision "yes let's add job control"): built against the fork stream's interfaces. On the fork kernel bin/sh/test/jobs.mjs passes 10/10 (Ctrl-Z, Stopped line, status 148, jobs, bg, fg, Ctrl-C, Done notice, a job stopped by kill -STOP reported, kill %1 of a stopped job). On main the same script passes its 2 checks for that case: fg says there is no job control, Ctrl-Z hangs nothing and Ctrl-C still works.
- Debian maintainer scripts (74 scripts of 48 packages from the pkg stream's extracted control files): all 74 parse with `sh -n` (the original shell had no -n at all). Run for real in a private image: 26 exit 0, 23 of them with nothing missing. What stops the others is listed under "Needs from others".
- Size of /bin/sh: 103,574 bytes before; 129,340 after the POSIX work; 137,347 with job control (+33,773, +32.6% in all; built against the fork libc: 138,482). The start-up timing below was taken before job control was added and was not repeated (job control adds nothing to `sh -c` start-up: no system call unless -m is given). Memory of a running sh: 1408 KiB before and after. Start-up: no difference measurable (2000 runs of `sh -c true`: median 787 ms before, 756 ms after; the /bin/true control alone varied 606 to 967 ms; load 2.8 to 3.0).

## Needs from others
- kernel stream: `umask` (Linux 166). The shell calls it and says "umask: the kernel has no umask call yet" on ENOSYS; two maintainer scripts (tzdata.postinst, libpam-modules.postinst) stop on that under set -e.
- tools stream: maintainer scripts called `update-alternatives` (18 scripts), `dpkg-maintscript-helper` (15), `dpkg-divert` (5), `getent` (2), `groupadd`, `adduser`, `dpkg` (1 each); debianutils.postinst used a `cp` option our cp lacks ("usage: cp [-r] src... dst"). Five scripts source `/usr/share/debconf/confmodule`, one `/usr/share/dpkg/sh/dpkg-error.sh` (package files, not shell). sed, mktemp and realpath from the tools worktree did not compile against main's libc at 08:55 (they need that stream's libc changes), so they were not in my test image.
- fork stream (kernel side of job control), what is still missing for full job control: SIGTTIN and SIGTTOU are not generated (a background job that reads the terminal is not stopped; it competes with the shell for input; one that writes just writes); the tty does not save and restore a stopped program's terminal modes (the shell does not either: a full-screen program stopped with Ctrl-Z and resumed with fg gets whatever modes the shell left); Ctrl-Z never stops a session leader (by design there).

## Documentation notes
### Changes of 2026-11-26 10:05 (what the documents must now say differently; the current wording is in sh-main2's unstaged edits)
- sh.1 BUILTINS: replace "(. and source look for a name without / in PATH, then in the current directory)" with "(. and source look for a name without / in PATH only; in a script, a file that is not found ends the shell)".
- sh.1 BUGS: drop "the last stage of a pipeline runs in this shell, so `echo x | read v` sets v;". Add to COMMANDS or a note: "each command of a pipeline runs in a subshell, so `echo x | read v` does not set v in this shell".
- sh.1 BUILTINS umask: "umask [-S] [mode]: the shell keeps the mask; it reaches the kernel when the kernel has the call". (Nothing about an error.)
- sh.1 (EXIT STATUS or BUILTINS): test and [ are also the program /bin/test (for find -exec, xargs, env).
- DECISIONS.md: row 69: `.` now PATH only (owner: "follow posix"); umask: the shell keeps the mask and succeeds, passed to the kernel when it has the call (owner asked for the POSIX-faithful behaviour); row 76 (last stage) is decided: subshell, as dash and bash (owner: "for now bash as long as it follows posix, we can look into zsh as a deferred task"); a zsh-like last stage in the shell is a deferred item, reachable only by the internal switch LASTPIPE_IN_SHELL in bin/sh/exec.c.
- STATUS.md row 17: conformance 858 of 859 (the 1: umask-effect, needs file modes); add /bin/test. Row 54: drop "the last stage of a pipeline runs in the shell itself" and "`umask` reports an error until the kernel has the call".
- ARCHITECTURE.md (sh paragraph): "every pipeline stage but the last" becomes "every stage of a multi-stage pipeline"; drop "The last stage of a pipeline runs in the shell itself, so `echo x | read v` sets `v` (owner choice pending)"; add: "umask is kept by the shell and passed to the kernel (166) when it has the call"; add: "bin/sh/testexpr.c holds test/[; bin/test.c builds the same code as the program /bin/test".
- DEVELOPMENT.md conformance row: "858 of 859; the known failure is umask-effect (no file modes on main)".
- Makefile note for /bin/[ (not done): a program cannot be named `[` through bin/NAME (make treats [ as a pattern). Options: (a) one line in the initrd rule copying $(B)/bin/test to $(B)/root/bin/[ (the program already acts as [ under that name); (b) leave /bin/[ out (the builtin covers the shell; find/xargs use `test`). Also: $(B)/bin/test depends only on bin/test.c, so a change in bin/sh/testexpr.c does not rebuild /bin/test until bin/test.c is touched or a fresh B= is used; a Makefile dependency line would fix it.

Facts for the documents stream (code in bin/sh/; verified by the runs above). Proposed manual page text follows.
- New file layout: `tools/tests/sh-posix.cases` (cases, edit these), `tools/tests/sh-posix.mjs` (`--gen` regenerates the expected values with a host shell, `--host` runs the generated file on the host, default runs it in UC.OS in chunks of 60 and exits 1 on any failure), `rootfs/usr/share/tests/sh-posix.sh` (generated; `sh /usr/share/tests/sh-posix.sh [FROM [TO]]` in UC.OS). Test suite row for DEVELOPMENT.md: "shell conformance | `node tools/tests/sh-posix.mjs --build=B` | 845 of 855; the 10 known failures are listed in the stream notes". The generator writes scratch files under $TMPDIR: set TMPDIR to a build-* directory on this machine (/tmp is a RAM disk).
- New component test: `bin/sh/test/jobs.mjs` under tools/shot.mjs (10 checks with kernel job control, 2 without).
- STATUS.md: the shell now has the POSIX set options, trap, command, getopts, readonly, times, kill, umask, exec CMD, local, type, fg/bg/jobs/disown; errexit with the POSIX exceptions; special-builtin and expansion errors end a non-interactive shell (status 2).
- ARCHITECTURE (shell section): subshells still run in the shell's own process. What a subshell changes is put back at its end: variables, functions and aliases (journal in main.c), positional parameters, options, traps (a subshell sees its parent's traps for printing; its own EXIT trap runs at its end), $!, umask, the directory and descriptors (the last three are saved only when the subshell is about to change them: exec, cd, umask). `exit`, `break`, `continue`, `return` inside a subshell end only the subshell. Every stage of a pipeline but the last runs as such a subshell; the last runs in the shell itself (owner choice pending). A write to a pipe with no reader inside a subshell ends that subshell with status 141, as SIGPIPE would.
- exec CMD: execve (221). Inside a subshell, and on a kernel without execve (ENOSYS, today's main), CMD runs as a child and the shell (or subshell) exits with its status; no EXIT trap runs. Code: exec_cmd() in bin/sh/exec.c. Raw system call, no weak symbol needed: on main the kernel answers ENOSYS.
- Signals: trap installs a handler with sigaction (SA_RESTART) that only marks the signal; the action runs at the next safe point (between commands, in loops). On main, sigaction only records, so signal traps never fire except when the shell's own kill builtin targets $$ (it runs the trap itself). On the fork kernel verified: trap on TERM sent by a child runs; `trap '' TERM` is inherited by spawned children.
- Job control: kernel support is detected once with rt_sigprocmask (135; ENOSYS on main). With it, `set -m` is on in an interactive shell (off in scripts, `set -m` turns it on); the shell sets VSUSP to Ctrl-Z in the termios it uses for commands; every pipeline, background ones too, gets its own process group; the terminal goes to the foreground group and back (TIOCSPGRP); waits use WUNTRACED; a stopped job prints `[n]+  Stopped  cmd` and gets status 128+signal; the rest of the command list goes on (as in dash and bash). `kill %n` signals the whole process group, and sends SIGCONT after a terminating signal to a stopped job. Without kernel support: `set -m` and `sh -m` print "job control needs kernel support this system does not have yet", fg and bg print "no job control on this kernel", and pipelines of an interactive shell still get their own group (Ctrl-C works as before). Code: the jobs section of bin/sh/exec.c, jobs_init() called from main.c.
- main.c changes (for the merge with the fork stream's 2-line edit): the variable code (readonly flag, export without a value, allexport, journaling of functions and aliases), alias listing format, `run_exit_trap()` in sh_exit, `set -v` echo in repl, the option loop replaced by `parse_args()` (builtin.c) plus `shell_start()`, stdin script arguments for -s, `jobs_init(tty)`. None touches the lines the fork stream changed; checked by applying their 2 lines on top: they apply unchanged.
- Line count of bin/sh/: about 4,400 (was 3,362).

### Proposed text for rootfs/usr/share/man/man1/sh.1 (changed sections only)
```
SYNOPSIS
       sh [-abCefimnuvx] [-o option] [-c command [name [arg...]]
          | -s [arg...] | file [arg...]]

DESCRIPTION
       sh is a POSIX shell written for UC.OS. External programs are
       started with spawn(); builtins, functions and compound
       commands run inside the shell itself. Subshells, ( list ) and
       $(list), also run inside the shell: what they change is put
       back when they end.

OPTIONS
       Every letter of set can be given to sh, with - to turn it on
       and + to turn it off; -o name likewise.
       -c        run the first operand as a command; the next
                 arguments become $0, $1...
       -s        read commands from standard input; the operands
                 become $1...
       -i        interactive even if stdin is not a terminal

SET OPTIONS
       -a allexport   export every variable that is assigned
       -C noclobber   > does not overwrite a file (use >|)
       -e errexit     exit when a command fails, except in an if,
                      while or until condition, before && or ||,
                      or after !
       -f noglob      no file name expansion
       -m monitor     job control (on in an interactive shell when
                      the kernel can stop programs)
       -n noexec      read commands, do not run them
       -u nounset     an unset variable is an error
       -v verbose     print input as it is read
       -x xtrace      print each command before running it
          pipefail    a pipeline fails if any stage fails
       set -o lists them; set +o prints commands that restore them.

SPECIAL PARAMETERS
       $- the options in effect, $LINENO the current line, $PPID
       the parent's pid, $OPTIND and $OPTARG for getopts.

BUILTINS
       . file          run file here; a name without / is looked
                       for in PATH, then in the current directory
       command [-p] [-v|-V] name [args]   run name, skipping
                       functions; -v / -V say what name is
       exec [cmd [args]]   with redirections only: they stay;
                       with a command: replace the shell
       getopts optstring name [args]
       jobs [-l|-p]  fg [job]  bg [job]  disown [job]
       kill [-s sig | -sig] pid|job...  kill -l [status]
       readonly [-p] name[=value]...
       times           this shell's CPU time
       trap [action] condition...   EXIT (0), and signal names or
                       numbers; '' ignores, - resets; no operands
                       lists the traps
       umask [-S] [mode]
       wait [pid|job...]
       A job is %n, %%, %+, %-, %string or %?string.
       Special builtins (. : break continue eval exec exit export
       readonly return set shift times trap unset) are found before
       functions; an error in one ends a script.

JOB CONTROL
       When the kernel can stop programs, Ctrl-Z stops the
       foreground job and prints [n]+ Stopped. fg brings a job back,
       bg lets it run in the background. A background job that ends
       or stops is reported before the next prompt. Without that
       kernel support set -m is refused and Ctrl-Z does nothing.

SIGNALS
       Traps on signals run between commands. On a kernel that
       delivers no signals only the EXIT trap runs, and a trap for
       a signal the shell sends to itself with kill.

BUGS
       No fork means some things differ from other shells: a
       background & list of builtins or compound commands runs in
       the foreground; the last stage of a pipeline runs in this
       shell, so `echo x | read v` sets v; two builtin stages of a
       pipeline run one after the other, so an endless first stage
       never ends.
```

## Assumptions and questions for the owners
1. Last stage of a pipeline: in the shell itself (today's behaviour, like ksh and zsh) or in a subshell (dash, bash). POSIX allows both. Today `echo x | read v` sets v, and `true | cd /tmp` and `echo | exit 3` change the shell itself. Option A keep (3 cases fail against dash's values). Option B subshell (scripts written for dash behave the same; `| read` idioms that rely on ksh break). Cost of B: one line in run_pipeline.
2. `.` with a name without a slash: PATH, then the current directory (today's behaviour, bash outside POSIX mode). Option: PATH only (POSIX, dash).
3. `~name` becomes /home/name without a user database (today's behaviour; POSIX leaves it unexpanded when the user is unknown).
4. Reference shell: bash 5.3 in POSIX mode with 26 dash overrides written from knowledge of dash, because dash is not installed. Option: install dash on the host and regenerate (`node tools/tests/sh-posix.mjs --gen --shell=dash`); differences would then show.
5. Exit statuses where shells differ, chosen as dash: 2 for expansion errors and special-builtin errors that end a script; 127 for `command -v`/`-V`/`type` of an unknown name (bash: 1).
6. umask on a kernel without the call: an error message and status 1 (as the brief asked). Before, umask printed a fixed 0022 and accepted any mode silently. Consequence: two Debian scripts stop there until the kernel has umask.
7. Builtins added that also exist as programs: kill (needed for %jobs and signal names), printf already was. /bin/kill stays.
8. Job control details assumed: a stopped foreground job does not stop the rest of the line (dash, bash); no warning when exiting with stopped jobs (bash warns once); `bg` takes one job.
9. Signal traps on main: the kill builtin runs a trap when the target is the shell's own pid, so `trap ... TERM; kill $$` works on both kernels. Reverse: delete that block in b_kill.
10. exec CMD inside a subshell runs CMD as a child (it cannot replace the process, which is also the parent shell).

## What I left behind
- In my worktree (git-ignored, real disk): build-base (original shell image), build-sh, build-shx (with tools-stream programs and the maintainer scripts), build-shd (full image), build-scratch/ (25 MB: the fork-tree copy with its builds, the maintainer scripts and driver, test outputs, helper scripts).
- Empty directories of mine under a scratch folder (their files are removed; the owner may remove the directories): forktree, basetree, sh-debscripts, sh-survey, shposix-7qWIxz, shposix-CXARh7, shposix-EVSUDM, shposix-HX7Vjs, shposix-Oq4foM, shposix-tR94Ow, shposix-host-ApVUcw, shposix-host-Lce7mN, shposix-host-xTMEhP (all 0 bytes now).

## Log
### 2026-11-26 10:05
Owner answers applied in sh-main2 (working tree only):
- Last pipeline stage now runs in a subshell (dash, bash). Old behaviour behind `#define LASTPIPE_IN_SHELL 0` in bin/sh/exec.c (not a user option; for a possible zsh-like mode later).
- `.` (and `source`) search PATH only for a name without a slash. Not found: the message `.: NAME: not found`, status 1 in an interactive shell, and a special-builtin error that ends a non-interactive shell (status 2), as POSIX says.
- umask: the shell keeps the mask itself (starts from the kernel's value if the kernel has umask 166, else 022), sets it, prints it (octal, -S), accepts symbolic modes, hands it to the kernel when it has the call, succeeds on ENOSYS; a subshell's change is put back at its end.
- Bug from the tools stream (sh-status-bug.sh): still failed (st=0). Cause: in an assignment-only command (`st=$?`) the shell set $? to 0 before expanding the assignment (the original shell did the same). Fixed in run_inproc (bin/sh/exec.c); reproducer now st=127 on main (127 because main has no tr; bash gives 1 with tr's error, 127 without tr). Cases fix-status-in-assignment and fix-status-subshell-redirect-function added.
- A backslash at the very end of a complete text (-c, script, eval) is now literal; a final backslash-newline joins into the end (run_text in exec.c).
- /bin/test added: bin/test.c (19 lines) includes bin/sh/testexpr.c, where the builtin's test code now lives (moved out of builtin.c, unchanged except the name sh_test and that "[" is recognised by the last path component). /bin/[ not added (needs a Makefile line; see notes).
- Results: conformance 858/859 (only umask-effect fails: no file modes on main); sh-tests 238/238; make survey 62/63 (tr missing on main); jobs.mjs 2/2 (no job control on main); welcome.mjs 2/2; interactive.mjs 33/33. Not re-run in this round: the fork-kernel copy (job control 10/10 was measured before; the pipeline change does not touch job control code), libctest, ktest, desktop screenshots. Regenerated expectations: only the 4 new cases were added; no existing expected value changed (diff of the generated file has no removed line).
- The two Debian scripts that stopped on umask get further: tzdata.postinst stops at `. /usr/share/debconf/confmodule` (debconf not installed), libpam-modules.postinst at `touch /etc/security/opasswd` (/etc/security does not exist).
- Size: sh 137,929 bytes, test 15,285 bytes.
### 2026-11-26 09:30
Job control added (owner decision relayed by the development stream). Fork kernel: jobs.mjs 10/10, interactive.mjs and welcome.mjs pass. Main: jobs.mjs 2/2 (unavailable path), interactive 33/33, welcome 2/2. Found and fixed on the way: options saved for subshells covered only 12 of 15 flags (-v and -x were not restored); exec inside an in-process subshell replaced the whole shell on the fork kernel (it now runs the command as a child); an endless builtin loop feeding a pipe whose reader had gone never ended (it now ends with 141). Moved all my scratch files from /tmp to build-scratch/ (machine notice) and removed my files under /tmp.
### 2026-11-26 09:15
Fork copy (fork worktree copied privately, my shell sources dropped in, their 2 lines in main.c re-applied unchanged): sh-tests 238/238, sh-posix 845/855 (same set as main). Verified on the fork kernel: a TERM sent by a child runs the trap; exec keeps the pid; `trap '' TERM` is inherited. On main the same checks show the fallbacks (shell killed, other pid, not inherited).
### 2026-11-26 08:58
Implemented: set options (-a -b -C -e -f -h -m -n -u -v -x, -o names incl. pipefail, set -o/+o listing, set -), sh option letters (-ec, -s, -o, +x, -), errexit with the POSIX exceptions, trap (EXIT and signals; signal handlers via sigaction), command -v/-V/-p, exec CMD (execve 221, fallback spawn+wait+exit on ENOSYS), getopts, printf * and %e %g, readonly, unset of functions, kill builtin with names and %jobs, times, umask (kernel call 166, ENOSYS reported), wait with stored statuses, $PPID $LINENO $OPTIND $IFS, [[:class:]], POSIX field splitting, $@/$* rules, noclobber and >|, special builtin errors and expansion errors end a non-interactive shell, in-process subshells now restore functions, aliases, traps, options, umask, $!, and save descriptors and cwd lazily. Fixed: redirection to a descriptor that open() returned itself (fd 3 lost), test with 1 or 2 arguments, wait after reaping.
### 2026-11-26 08:34
Stream file created. Cases file and runner written; runner checked against host bash: 750/761, the 11 others are cases where the expected value is dash's (bash differs).
