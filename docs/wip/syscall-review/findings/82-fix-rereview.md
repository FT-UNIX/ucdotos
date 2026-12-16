# PR #82 fixes (tree dde4c41 on 7a5ee27) re-review, 2026-12-04. Copy sysrev-work/p82fix-r, log p82fix-r.run.log, probe bin/rv82x.c. Wasm-header fuzz (rv82x fuzz 400) NOT run: stopped for low system memory.
All 7 original findings fixed; 6 proved by running, ru_nvcsw by reading. Variants tried: sibling group killed by hangup in pass 2, pdeathsig chain, all set*id paths, mixed waitid children.
New, all low:
1. proved: exec raises an unprivileged hard RLIMIT_STACK (resource.c:202 res_program `if (max < s) max = s`): uid 1000 {256K,512K} -> {1M,1M} after exec, inherited. Linux never raises hard without privilege. Fix: soft = min(stack, hard), or document.
2. proved, documented: u32 limit storage accepts prlimit64 {2^33,2^32} (64-bit Linux EINVAL; 32-bit Linux same as here); 0xffffffff reads back infinity.
3. read: stack_size() overstates for non-stack-first programs with only passive data segments (resource.c:192). No current program. Fix: return 0 then.
4. read: wasm parser bounds-checked; hostile wasm affects only its own RLIMIT_STACK; lx answers its own.
Outside diff: worker-proto ext.mjs park() ignores -2 (prototype); sched_yield 60.9 us/call measured under load, worth a look.
