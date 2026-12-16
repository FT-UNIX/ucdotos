# net: how UC.OS reaches the internet with no setup on the user's side (study + prototypes)

- **Branch / worktree:** none (detached worktree `.worktrees/net`, nothing committed)
- **Owner:** research agent of the development stream (stream "net")
- **State:** ready for review (study written, three prototypes run in Chromium)
- **Updated:** 2026-11-26 09:50
- **Next step:** owners read docs/NETWORK-ACCESS.md (worktree) and take the decisions in its section 9
- **Waiting on:** owners

## Done so far
- endpoint table (curl with Origin + real page in Chromium 158; all 338 Debian and 336 https Ubuntu mirrors): docs/NETWORK-ACCESS.md section 2
- browser API table, tested where possible: section 3
- prototypes, all run end to end from a C program inside UC.OS in Chromium: host fetch route (16.4 MB/s from files.pythonhosted.org), narrow allow-listed CORS proxy (24.3 MB/s from deb.debian.org), Wisp-framed TCP relay (28.4 MB/s from deb.debian.org over hand-written HTTP; TLS 1.3 ServerHello from deb.debian.org and github.com through it): section 5
- hosting limits and terms (Cloudflare, Deno, Vercel, Fly.io): section 6; safety section with tiers, 42 login, BYO relay: section 7
- files: docs/NETWORK-ACCESS.md, tools/net-proto/ (10 files), boot/net-proto/ (4 files); host.mjs, kernel, libc untouched

## Needs from others
- nothing. The colleague's network stack is not in this repository; section 8 lists the host interfaces each design needs, for them to compare with.

## Documentation notes
- for the documents stream, only if the owners adopt something: DECISIONS.md "Networking" row could point to docs/NETWORK-ACCESS.md; the facts that a page cannot open sockets and that no Debian/Ubuntu official mirror sends CORS are tested (section 2, 3). No shared document was edited.

## Assumptions and questions for the owners
- see docs/NETWORK-ACCESS.md section 9 (tiers, endpoint shape, where TLS ends, who may use wider access, hosting, relay protocol, the sdu mirror, OpenPGP in apt, call numbers)
- assumed (mechanical, prototype only): private call numbers 600-614; Wisp v1 framing for the relay prototype; both trivially changed

## Log
### 2026-11-26 08:51
Started. Plan: (1) endpoint table from curl and from a real page, (2) browser API table,
(3) relay designs and hosting, (4) two prototypes: host fetch extension, local relay, (5) fit with the OS.

### 2026-11-26 09:10 (PRELIMINARY endpoint findings)
Tested with curl (Origin header) and from a real page in headless Chromium 158 (page origin http://127.0.0.1).
- Debian: 0 of 338 mirrors in Debian's official list send a usable Access-Control-Allow-Origin
  (one sends the invalid value "0"). deb.debian.org, its Fastly backend, security, snapshot, ftp.debian.org: no CORS.
- Ubuntu: 1 of 336 https mirrors on Launchpad sends `Access-Control-Allow-Origin: *`: mirrors.sdu.edu.cn
  (Shandong University, China). It also serves Debian with CORS. Speed from here: about 62 KB/s on one sample.
  archive/ports/security.ubuntu.com and the country mirrors: no CORS.
- git smart HTTP (info/refs, git-upload-pack) on github.com, gitlab.com, codeberg.org, git.kernel.org: no CORS.
  So `git clone` from a page needs something outside the browser.
- GitHub: raw.githubusercontent.com and api.github.com are readable (ACAO *); codeload.github.com answers
  ACAO https://render.githubusercontent.com only (refused for us); release assets (release-assets.githubusercontent.com): no CORS.
- Readable from a page (ACAO *): registry.npmjs.org (metadata and tarballs), pypi.org (simple, json),
  files.pythonhosted.org (GET yes, HEAD refused), crates.io api, static.crates.io, cdn.jsdelivr.net (GitHub and npm files),
  unpkg.com, gitlab.com api, codeberg.org api, DoH: dns.google (json and wire), cloudflare-dns.com (wire), dns.quad9.net (wire).
- Not readable: index.crates.io, gitlab raw, codeberg raw, ftp.gnu.org, cdn.kernel.org.
- `credentials: include` fails everywhere with ACAO * (expected). Range "bytes=0-1023" needs no preflight in Chromium (spec: safelisted).
Conclusion so far: apt from official mirrors and git clone cannot work from a page alone. A relay or a CORS-adding endpoint is needed.

### 2026-11-26 09:30 (browser API probe, Chromium 158 headless, tools/net-proto/api-probe.mjs)
- From a real https page (https://example.com) http:// fetches are blocked as mixed content ("must be served over HTTPS"). Tested.
- No TCPSocket/UDPSocket in a normal page (Direct Sockets is Isolated Web Apps only). Tested: typeof is undefined.
- WebSocket to a raw TCP service fails at the handshake (ERR_INVALID_HTTP_RESPONSE); to port 25: ERR_UNSAFE_PORT. Tested.
- WebTransport to an ordinary https site: "Opening handshake failed" (needs an HTTP/3 WebTransport server). Tested.
- WebRTC: only ICE to a STUN server (got host + srflx candidates); no arbitrary UDP. Tested.
- Request streaming: duplex 'full' rejected by the API; 'half' over HTTP/1.1 fails with ERR_ALPN_NEGOTIATION_FAILED (needs HTTP/2+). Tested.
- Public https page -> http://localhost helper: refused, "Permission was denied for this request to access the loopback address space" (Local Network Access). Tested headless (no prompt shown).
- DoH from a page works: cloudflare-dns.com JSON (with accept: application/dns-json) and wire POST; dns.google JSON and wire GET; dns.quad9.net wire GET. dns.google wire POST fails its preflight. Tested.
- git-upload-pack POST to github.com: preflight fails (no CORS). Tested.

### 2026-11-26 09:19 (old Chromium profiles left in /tmp by this stream, for the owner; nothing deleted)
- 3.1M	/tmp/ucos-net-chromium-3xRI2c
- 3.6M	/tmp/ucos-net-chromium-8vS7Ax
- 0	/tmp/ucos-net-chromium-AarY7M
- 3.1M	/tmp/ucos-net-chromium-ajwelz
- 3.1M	/tmp/ucos-net-chromium-ARae4N
- 3.1M	/tmp/ucos-net-chromium-aYKKwH
- 28K	/tmp/ucos-net-chromium-BUs48Z
- 162M	/tmp/ucos-net-chromium-hacTu8
- 3.1M	/tmp/ucos-net-chromium-HoLBac
- 3.1M	/tmp/ucos-net-chromium-InLj9D
- 3.1M	/tmp/ucos-net-chromium-jjUSSL
- 3.4M	/tmp/ucos-net-chromium-maZbrR
- 3.6M	/tmp/ucos-net-chromium-MQPJWS
- 3.8M	/tmp/ucos-net-chromium-pNPIKB
- 3.5M	/tmp/ucos-net-chromium-qUMR2N
- 3.1M	/tmp/ucos-net-chromium-VAEnP1
- 3.1M	/tmp/ucos-net-chromium-wDsky1
From now on the profile is build-net/chromium-profile in the worktree, disk cache off.

### prototypes
- Both run end to end in Chromium 158. One 12-command run hung at its last command while /tmp was out of quota; not reproduced in 2 reruns.

### 2026-11-26 09:40 (PRELIMINARY: safety of an endpoint the project runs; full section in docs/NETWORK-ACCESS.md, section 7)
Evidence read so far:
- Public cors-anywhere demo: Heroku asked the maintainer to shut it down over abuse; from 2021-02-01 it is opt-in per browser, 50 requests/hour (github.com/Rob--W/cors-anywhere/issues/301).
- corsproxy.io: free only for localhost/dev origins (10,000 requests and 1 GB a month); production origins must pay.
- WebVM chose Tailscale (user brings an account and exit node) so that the operators are not "responsible for users' traffic" (labs.leaningtech.com).
- Tor: "Exit relays have the greatest legal exposure"; abuse complaints go to the operator; do not run from home (community.torproject.org).
- Platform terms: Cloudflare self-serve agreement 2.2.1(j) forbids using the services "to provide a virtual private network or other similar proxy services"; Deno Deploy lists "Forward proxy" and "VPN" as not acceptable (reverse proxy acceptable) and forbids Deno.connect to port 443 (TLS-over-TLS proxies); Vercel AUP: may not "Scrape, proxy, act as a VPN"; Fly.io AUP: no "proxying ... spam", no "network or application scanning".
Conclusions so far (reasoning, not tested):
- No design gives anonymous users unrestricted access safely: an endpoint that connects anywhere for anyone is an open proxy by definition; every control either narrows WHAT can be reached (allow-lists, ports) or WHO can use it (login, invite), or only slows abuse (rate limits, proof of work, Origin checks that any non-browser client can fake).
- Safe-ish for anonymous users: a narrow read-only allow-listed proxy (package mirrors, source hosts; GET/HEAD and git-upload-pack POST only). Prototype tools/net-proto/mirror-proxy.mjs works: Debian Release, 10 MiB of Contents, GitHub info/refs and a release asset through it from inside UC.OS; example.org refused.
- Wider access: tie to identity (42 intra OAuth "log in with 42", or club-issued tokens) with per-user quotas and revocation; or "bring your own relay" under the user's own account (moves responsibility; platform terms above forbid general proxies on Cloudflare, Deno, Vercel).

### 2026-11-26 09:50
Study written: docs/NETWORK-ACCESS.md in .worktrees/net (sections 1-10, safety in 7). Mirror-proxy prototype works
(Debian Release and 10 MiB of Contents, GitHub info/refs, a release asset via its redirect; example.org 403).
Same Contents bytes through relay and proxy (hash e4845193); Release via sdu mirror and via relay: same hash.
ws:// from an https page: SecurityError (tested). Debian trixie main amd64 = 68,829 packages, 120.0 GB; sources 100.6 GB.
Nothing committed. No Chromium left running.
