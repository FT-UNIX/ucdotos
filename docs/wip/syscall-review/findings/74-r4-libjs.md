# PR #74 round 4 (tree ed73182) libjs review, 2026-12-04. Work: sysrev-work/web4-b, binaries/probes sysrev-work/web4-b-bin (t/, stall.c, ./stall_o2 FILE 200)
No memory-safety or GC-rooting bug; ASan/UBSan, GC stress and fuzz clean. All old reproducers (rounds 1-3) pass.
1. MEDIUM proved: bound chain calls walk the chain twice per call, no polling (vm.c:375 bound_chain/bound_fill; obj.c:1078 obj_is_ctor): 20k chain stops 4.7 s after close; 200k chain f()/new f()/forEach still running after 30 s. Fix: flatten at bind time, or charge chain length.
2. MEDIUM proved: str_index_of (str.c:237) long-pattern search polls every 65,536 starts only: indexOf stops 13.6 s after close, split 11.7 s; includes/replaceAll/split share it. Fix: weight poll by compared length, or two-way/KMP.
3. MEDIUM proved: concat dense fast path 32-bit length wrap (b_array.c:603; check only on slow path :613; arr_push/arr_define_index obj.c:316/660 len wraps to 0): length 1 with keys past length; length 0. Fix: same check on dense path; arr_push refuses len 0xFFFFFFFF.
4. MEDIUM proved: sloppy direct eval `var x` over caller's const/let writes it (compile.c:723 js_compile_eval); standard SyntaxError.
5. LOW: sloppy direct-eval var/function become globals (documented in parse.c); super() in direct eval in derived ctor throws.
6. LOW proved: for await over sync iterable never calls return() when body throws (b_iter.c:163).
7. LOW proved regression: apply/Reflect.apply turn holes into undefined even when prototype has the index (b_object.c list_from_arraylike dense path ignores OF_ARRSLOW).
8. LOW read: class computed keys / extends compiled in enclosing sloppy function: not strict there.
Item 9 (abort on OOM): kept, made uniform (jm_xmalloc etc.); a few open-coded malloc+abort remain (vm.c bound_args, compile.c push_ctx/inline_finally, b_promise.c enqueue_job). Owner question unchanged.
Claims: jstest 1656 confirmed (ASan --api); GC stress 16 KiB 1602/0; every-safe-point: 21-review and 23-review3 time out at 300 s (no failure); -m32 not run. 57 of 61 hostile loops stop within 51 ms.
