# PR #74 round 4 (tree ed73182; tested on merged 21adb9d) libweb/web review, 2026-12-04. Work sysrev-work/web4-a (h/ harnesses, repro/, sk/sk.c, logs hostile.log repro.log scale*.log)
Old reproducers: all pass (uaf, dup, order, marks/viable/pins, tables, exfil/origin/fetch/dl refused for every file: form, error hooks muted). env-setter still leaks (accepted policy). proxy passes only because libjs has no Proxy: if Proxy is added, a has/get trap on global would leak local-file identifiers (flag for owner).
1. HIGH proved: 95 KB script-free page crashes web, 20 s block: '<p>' + '<b id=N>x</p><p>' x N -> reconstruct_afe (html.c:1060) rebuilds all <b> per <p>: N^2/2 nodes (N=3000: 4.5 M nodes, 1.6 GB native; UC.OS 19 s; N=5000 killed by signal 11). Unchecked allocations style.c:390/391,1070,1074,1091,1332,1504. Parse/style/layout never check web_stopped. Fix: cap reconstruction (512 open elements as Blink), node budget, checked allocs, web_poll honours stop.
2. MEDIUM proved: adoption() formatting-list scan quadratic (html.c:1092): <b><span><div> + <i id=k>xN + </b>xN: N=40k 615 KB -> 13 s native, not stoppable. Fix: per-tag position lists.
3. MEDIUM proved: s_outerHTML (script.c:896-902) checks e->parent, then toString (page code) can remove e, then reads e->parent->type: NULL deref crash (repro/outer-detach.html). Pre-round-4. Fix: convert first, re-check.
4. LOW-MED read: ~/.config/web/sites lost-update race between windows (main.c:202-221); rewrite drops hand lines; leading spaces not trimmed. Fix: re-read before toggle, temp+rename.
5. LOW proved: exact-host match OK, but trailing dot evil.com. / evil.com%2e escape a site turned off. Fix: strip trailing dot.
6. LOW proved: web --dump-dom recursion unbounded (dom.c:528-569), O(depth^2) output; 20k nested divs signal 11.
7. LOW read: --dump-* ignore --no-scripts and web.uconf; `web --no-scripts --dump-layout X` opens a window at "--dump-layout".
8. LOW read: busy-script input queue holds 64 events (main.c:560-571), mouse moves push out clicks.
Harness note: libjs/mem.c:52 pointer-overflow UB (bump NULL + n) under UBSan.
Fine: scripts toggle (no script state at all when off; javascript: never run; escaping; redirects), <noscript> both modes, tree fuzzer 31,000 docs ASan clean, tables/grid caps, parser cases.
Claims: html5lib 1,967/1,973 and tokenizer 7,046/7,046 confirmed; webtest 97 in UC.OS; "stops at once on close" true for network waits and JS only, not parse/style/layout/images.
