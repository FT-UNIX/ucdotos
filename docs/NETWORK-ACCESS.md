# Network access from the browser: what works, what cannot, and what it would take

Study for the open decision "Networking" (DECISIONS.md, section 3). Stream `net`, 2026-11-26.
Nothing here is decided. The owners choose. Every claim is marked:

- **[tested]** run here, on this machine, with the command given. Chromium means headless
  Chromium 158 on Linux, driven by `tools/net-proto/cdp.mjs`.
- **[read]** taken from the documentation or page cited by URL, read on 2026-11-26. Not tested.
- **[estimate]** reasoning or arithmetic of this study. Not measured.

Other browsers (Firefox, Safari) were not tested. Nothing was deployed to any outside service.
No accounts were created.

## 1. The short answer

1. **A page can read a cross-origin response only if the server says so** (CORS headers).
   This is the browser's same-origin policy. It is a security property of every browser, not
   a gap in what we looked for. A page also cannot open TCP or UDP sockets, and an https page
   cannot load anything over plain http (mixed content). All three were confirmed in Chromium
   [tested], and the specifications say the same for every browser [read, section 3].
2. **What works with no relay at all** [tested, section 2]: npm (registry and tarballs), PyPI
   (index, JSON, files.pythonhosted.org), crates.io (API and static.crates.io), jsDelivr
   (any file of any GitHub repository or npm package), unpkg, raw.githubusercontent.com,
   api.github.com, the GitLab and Codeberg APIs, DNS over HTTPS (Google, Cloudflare, Quad9),
   and one Debian/Ubuntu mirror: mirrors.sdu.edu.cn (Shandong University, China).
3. **What cannot work without something outside the browser** [tested]: apt from the
   official Debian and Ubuntu mirrors (0 of 338 Debian mirrors and 1 of 336 https Ubuntu mirrors
   send CORS headers), `git clone` over https from GitHub, GitLab, Codeberg or kernel.org
   (smart HTTP has no CORS on any of them, and the POST needs a preflight they do not answer),
   GitHub release assets and archive tarballs, ftp.gnu.org, cdn.kernel.org, sourceforge,
   index.crates.io, and any non-HTTP protocol (ssh, git://, SMTP, IRC, plain TCP).
4. **Full access with zero setup for the user therefore means the project runs an endpoint.**
   Three shapes were built and run here (section 5):
   - a **URL-fetch route** through the browser's own `fetch` (no server; reaches only the
     hosts in point 2): 16.4 MB/s from files.pythonhosted.org into a C program in UC.OS;
   - a **narrow allow-listed proxy** that adds CORS headers for package mirrors and source
     hosts (sees all traffic, cannot be used as a general proxy): 24.3 MB/s from
     deb.debian.org into the same program, `git` smart-HTTP refs and a GitHub release asset
     through it, example.org refused;
   - a **TCP relay** over one WebSocket (sees only ciphertext when the OS speaks TLS itself;
     reaches anything, so it is an open proxy unless restricted): 28.4 MB/s from
     deb.debian.org over hand-written HTTP/1.1, and TLS 1.3 handshakes with deb.debian.org
     and github.com passing through untouched.
5. **No design gives anonymous users unrestricted access safely** (section 7.6). Every
   control narrows what can be reached, narrows who can use it, or only slows abuse.

## 2. What a page can reach on its own (endpoint table)

Method [tested]:
- `sh tools/net-proto/survey.sh`: curl 8.23 sends `Origin: https://example.org` and
  `Range: bytes=0-1023`, follows redirects by hand, prints the CORS headers of every hop.
- `node tools/net-proto/survey-page.mjs [--group=G] [--origin=local|https://example.com/]`:
  from a real page in Chromium, five fetches per endpoint: cors GET (credentials omit),
  cors GET with Range, cors HEAD, cors GET with credentials include, no-cors GET.
  Page origins: `http://127.0.0.1:PORT` (a secure context) and `https://example.com` (a real
  public https origin; its own page only).
- The endpoint list is `tools/net-proto/endpoints.txt`. Raw output was kept in
  `build-net/net-results/` (not in git).
- Full mirror lists: every mirror on https://www.debian.org/mirror/list-full (338 entries,
  one HEAD each, https first then http) and every https mirror on
  https://launchpad.net/ubuntu/+archivemirrors (336 entries).

"Readable" means a page gets status, body and the safelisted headers.
"no CORS" means the browser refused with "No 'Access-Control-Allow-Origin' header".
curl and the page agreed on every host where both ran.

| Use | Endpoint | Decisive headers (curl, with Origin) | From a page (Chromium) |
|---|---|---|---|
| apt | deb.debian.org (https and http), cdn-fastly.deb.debian.org | no ACAO | no CORS |
| apt | security.debian.org, snapshot.debian.org (302 to /file/...), ftp.debian.org | no ACAO | no CORS |
| apt | ftp.de/pt/us.debian.org over https | certificate does not match the name (curl error 60) | ERR_CERT_COMMON_NAME_INVALID; over http: no ACAO |
| apt | mirrors.kernel.org (301 to mirrors.edge.kernel.org), mirror.init7.net, mirrors.dotsrc.org, ftp.halifax.rwth-aachen.de | no ACAO | no CORS |
| apt | all 338 Debian mirrors | 327 answered 200 with no ACAO; mirrors.qlu.edu.cn sends `access-control-allow-origin: 0` (invalid, a browser refuses it); 10 errors or redirects | |
| apt | archive.ubuntu.com, ports.ubuntu.com, security.ubuntu.com, pt.archive.ubuntu.com | no ACAO | no CORS |
| apt | all 336 https Ubuntu mirrors | 317 answered 200 with no ACAO; mirrors.qlu.edu.cn `0` again | |
| apt | **mirrors.sdu.edu.cn** (Debian, debian-security and Ubuntu, https only) | `access-control-allow-origin: *`, `access-control-allow-credentials: true`, methods GET | **readable**, Range gives 206; its http vhost sends no ACAO (and http is mixed content from an https page anyway). Speed from here: 149 KB in 2.2 to 2.4 s (about 62 KB/s), one or two samples |
| git clone | github.com, gitlab.com, codeberg.org, git.kernel.org: `info/refs?service=git-upload-pack` | no ACAO | no CORS; the `git-upload-pack` POST fails its preflight |
| downloads | github.com/.../archive/... (302 to codeload), codeload.github.com | `access-control-allow-origin: https://render.githubusercontent.com` | refused: origin does not match |
| downloads | github.com release asset (302 to release-assets.githubusercontent.com) | no ACAO on either hop | no CORS |
| downloads | raw.githubusercontent.com | `*`, `cross-origin-resource-policy: cross-origin` | readable, Range 206 |
| API | api.github.com | `*`, expose ETag, Link, rate-limit headers | readable, Range 206 |
| API | gitlab.com/api/v4, codeberg.org/api/v1 | `*` | readable (gitlab raw and codeberg raw: no CORS) |
| packages | registry.npmjs.org (metadata and .tgz) | `*` | readable, Range 206 |
| packages | pypi.org simple and JSON | `*`, methods GET, max-age 86400 | readable |
| packages | files.pythonhosted.org | `*`, allow-headers Range, methods GET, OPTIONS | GET readable, Range 206; HEAD refused (no ACAO on HEAD) |
| packages | crates.io API, static.crates.io | `*` | readable; index.crates.io: no CORS |
| sources | cdn.jsdelivr.net (/gh/ and /npm/), unpkg.com | `*`, expose `*`, `timing-allow-origin: *` (jsDelivr) | readable, all headers visible |
| sources | ftp.gnu.org, ftpmirror.gnu.org (302 to a mirror), cdn.kernel.org, downloads.sourceforge.net | no ACAO | no CORS (ftp.gnu.org timed out from the page at 9 s) |
| DNS | dns.google `/resolve` (JSON) and `/dns-query` (wire, GET) | `*` | readable; HEAD refused; wire POST fails its preflight |
| DNS | cloudflare-dns.com `/dns-query` | `*` | readable: wire GET, wire POST, and JSON with `accept: application/dns-json` (without it: 400) |
| DNS | dns.quad9.net `/dns-query` wire GET | `*` | readable |

Also [tested]:
- `credentials: 'include'` fails on every host that sends `*` ("must not be the wildcard
  when the request's credentials mode is 'include'"). A page must fetch with credentials
  omitted. This costs nothing here: no use needs the user's cookies.
- `Range: bytes=0-1023` needs no preflight in Chromium. The Fetch standard safelists a single
  range with a start (`bytes=N-` or `bytes=N-M`) [read: https://fetch.spec.whatwg.org/#cors-safelisted-request-header].
- `mode: 'no-cors'` gives an opaque response: type `opaque`, status 0, no headers, an empty
  body, and no Resource Timing size or duration (`transferSize` and `duration` undefined
  for the entry) [tested]. It proves nothing about the content, and it cannot be read by a
  service worker either (the worker gets the same opaque response) [read: Fetch standard].
- From the https page, `http://archive.ubuntu.com/...` and `http://mirrors.sdu.edu.cn/...`
  were blocked: "This request has been blocked; the content must be served over HTTPS" [tested].

What this means [estimate]:
- **apt** from a page alone is possible today only through mirrors.sdu.edu.cn, a third
  party in China with no promise of service, about 62 KB/s from Lisbon in two samples.
  UC.OS's apt (pkg stream) checks SHA-256 sums from Release down but not yet the OpenPGP
  signature on InRelease (`.track/streams/arcpkg.md`), so a hostile mirror or proxy could
  serve altered packages until that check exists. This is true of every route in this
  document that does not end-to-end verify signatures.
- **npm, PyPI and crates.io downloads**, and **any file of a GitHub repository at a given
  ref** (through jsDelivr or raw.githubusercontent.com), work from a page with no relay.
- **git clone** cannot work from a page alone. jsDelivr and raw serve files, not git history.

## 3. Every browser API that can carry data out

| API | What it can reach | Enough for arbitrary TCP? | Evidence |
|---|---|---|---|
| `fetch` / XHR | HTTP(S) to any server; readable only with CORS; browser sets Host, Cookie, Content-Length, Connection and other forbidden headers itself; redirects followed or opaque | No: HTTP only, and CORS | [tested] section 2; forbidden header list [read: Fetch standard] |
| fetch request streaming (`duplex: 'half'`) | uploads a stream; needs HTTP/2 or HTTP/3 and CORS | No. `duplex: 'full'` is not even a valid value ("not a valid enum value of type RequestDuplex"); over HTTP/1.1: ERR_ALPN_NEGOTIATION_FAILED | [tested]; Chromium 105+, rejects HTTP/1.x, always preflighted [read: https://developer.chrome.com/docs/capabilities/web-apis/fetch-streaming-requests]. Firefox status not found; Safari did not support it per that page (undated) |
| WebSocket, WebSocketStream | a server that answers the WebSocket handshake | No. To a raw TCP echo service: ERR_INVALID_HTTP_RESPONSE; to deb.debian.org:443: "Unexpected response code: 200"; to port 25: ERR_UNSAFE_PORT | [tested]. This is the transport a relay uses |
| WebTransport | an HTTP/3 server that accepts WebTransport sessions | No. To deb.debian.org: "Opening handshake failed" | [tested]; Chrome 97+, Firefox 114+, Safari 26.4+ (caniuse feature pages; the main table did not agree yet) [read: https://caniuse.com/webtransport]. Also a relay transport |
| WebRTC data channels | another WebRTC endpoint (ICE, DTLS, SCTP); STUN/TURN servers for ICE | No. Gathering against stun.l.google.com gave host and srflx candidates, nothing else; the far end must be a WebRTC peer | [tested]. A TURN server relays only WebRTC traffic between peers, not TCP to a site |
| EventSource | HTTP GET, server to client, CORS applies | No | [read] HTML standard |
| `navigator.sendBeacon` | HTTP POST, response never readable | No | [read] Beacon spec |
| Service workers | intercept the page's own requests; their fetches follow the same CORS rules | No: cannot make a cross-origin response readable | [read] Fetch and Service Worker specs |
| no-cors / opaque | nothing readable (see section 2) | No | [tested] |
| Direct Sockets (TCPSocket, UDPSocket) | raw TCP and UDP | Yes, but only in Isolated Web Apps | [tested] `typeof TCPSocket` is undefined in a normal page; [read] restricted to IWAs (https://developer.chrome.com/docs/iwa/direct-sockets), IWAs run on ChromeOS and are in enterprise-only mode, installed by administrator policy, from Chrome 143 only from a Google-managed allowlist (blink-dev PSAs, https://groups.google.com/a/chromium.org/g/blink-dev/c/5cSZjgnJelk, https://groups.google.com/a/chromium.org/g/blink-dev/c/iTCPaBw6HxU). That is installation by an administrator, the opposite of zero setup |
| WebUSB, Web Serial, Web Bluetooth | devices attached to the user's computer, after a per-device permission prompt | No. Irrelevant: a USB modem would still need drivers and the user's hardware | [tested] `navigator.usb` and `navigator.serial` exist, `navigator.bluetooth` is undefined in headless Linux Chromium |
| Requests to localhost or the LAN | a helper on the user's machine | Only with a permission the user grants, and the helper must be installed | [tested] from https://example.com to http://localhost and http://127.0.0.1: "Permission was denied for this request to access the `loopback` address space" (headless: no prompt). [read] Chrome 142 shipped the Local Network Access prompt; Chrome 145 splits it into `local-network` and `loopback-network` (https://developer.chrome.com/blog/local-network-access) |
| DNS over HTTPS | name resolution | Not transport, but it gives real DNS to the OS | [tested] Cloudflare JSON and wire (GET, POST), Google JSON and wire GET, Quad9 wire GET all answered `deb.debian.org` with 4 A records |

**Conclusion [tested + read]:** no API available to an ordinary page opens a TCP or UDP
connection to an arbitrary host. Each one either speaks a fixed protocol to a cooperating
server (HTTP with CORS, WebSocket, WebTransport, WebRTC) or needs installation by the user
or an administrator (Direct Sockets, a localhost helper). Nothing newer was found.

## 4. Designs for full access, and where the TLS endpoint is

### 4.1 Shapes

| Shape | The page talks to | The endpoint does | OS needs | Serves |
|---|---|---|---|---|
| A. URL fetch, no endpoint | the target site, with `fetch` | nothing | a URL-fetch host call (prototyped) | curl/wget/apt for CORS hosts only |
| B. Narrow CORS proxy | the proxy, with `fetch` | fetches allow-listed URLs over https, adds CORS headers | the same URL-fetch call; nothing else | apt (any mirror on the list), curl/wget of allow-listed hosts, git clone over smart HTTP (GET info/refs, POST git-upload-pack) |
| C. Byte-stream relay per connection (websockify style) | relay, one WebSocket per TCP connection | opens the TCP connection, copies bytes | a socket-shaped host interface; TLS in the OS for https | everything over TCP |
| D. Multiplexed relay (Wisp style, prototyped) | relay, one WebSocket for all connections | same as C, many streams on one WebSocket, flow control per stream | same as C | same as C |
| E. Tunnelled IP (v86 wsproxy, WebVM Tailscale style) | relay or VPN node, frames over WebSocket | NAT or routing for Ethernet/IP frames | a TCP/IP stack in the OS and a packet interface | everything, including UDP and ICMP |

What existing projects do [read]:
- **websockify** forwards each WebSocket to one fixed target given on the command line, or
  to pre-configured targets chosen by token (https://github.com/novnc/websockify). A natural
  allow-list of one.
- **Wisp** multiplexes "multiple TCP and UDP sockets over a single websocket connection"; v2
  adds a handshake, password and key authentication
  (https://github.com/MercuryWorkshop/wisp-protocol/blob/v2/protocol.md). Used by v86,
  libcurl.js, epoxy-tls, the Wasmer SDK and others (project README).
- **v86** offers four backends: in-browser only, wsproxy (raw Ethernet frames to a relay),
  wisp (TCP only, guest TCP terminated in the browser) and fetch (HTTP only; "A CORS proxy
  server must be used to provide access to HTTP servers on the open Internet")
  (https://github.com/copy/v86/blob/master/docs/networking.md).
- **WebVM** uses Tailscale: the WireGuard client compiled to wasm reaches Tailscale's DERP
  relays over WebSockets, lwIP provides TCP/IP; the user logs in to their own Tailscale
  account and needs an exit node for the internet. The authors chose this to avoid running a
  proxy that "would make the operators responsible for users' traffic"
  (https://labs.leaningtech.com/blog/webvm-virtual-machine-with-networking-via-tailscale).
- **container2wasm**: a fetch-based mode whose in-browser proxy terminates the container's
  TLS "with its own certificate" and re-fetches; "Containers can't access to sites not
  allowing CORS access"; and a WebSocket mode with the stack on a host
  (https://github.com/container2wasm/container2wasm/tree/main/examples/networking/fetch).

### 4.2 Where TLS ends decides what the operator sees

- **TLS in the OS (shapes C, D, E):** the relay sees destination host, port, timing and
  sizes, never content. UC.OS must then contain its own TLS client [estimate below].
- **TLS at the endpoint (shape B, and container2wasm's fetch mode):** the endpoint sees every
  URL and every byte, including any credentials a user sends. Nothing new in the OS.
- **Shape A:** only the browser and the target site see the traffic; no third party.

**Estimate of a TLS 1.3 client written from scratch [estimate]:**

| Part | Primitives | Lines of C (rough) | Test vectors |
|---|---|---|---|
| hashes, MAC, KDF | SHA-256, SHA-384/512, HMAC, HKDF | 400 | NIST CAVP SHA, RFC 4231 (HMAC), RFC 5869 (HKDF) |
| AEAD | AES-128/256-GCM (constant-time AES is the hard part), ChaCha20-Poly1305 | 900 | NIST CAVP GCM, RFC 8439 |
| key exchange | X25519 (P-256 ECDH as fallback for the few servers without X25519) | 400 + 700 | RFC 7748, Wycheproof |
| signature verification | RSA PKCS#1 v1.5 and PSS (big integers, 2048 to 4096 bits), ECDSA P-256/P-384, Ed25519 | 1,500 | Wycheproof, NIST CAVP |
| certificates | DER/ASN.1 parser, X.509 chain building, validity dates, name constraints, SAN host-name match, a root store | 1,500 (+ root data) | x509-limbo or similar suites, real chains from the hosts in section 2 |
| protocol | record layer, handshake state machine, key schedule, alerts, session tickets optional | 2,000 | RFC 8448 (example TLS 1.3 handshakes, byte for byte) |
| **total** | | **about 7,000 to 8,000**, plus TLS 1.2 if old servers matter (about 1,500 more) | |

The root store is data, not code. The usual source is Mozilla's CA list; whether that
counts as third-party material under the project's rules is a question for the owners.
apt itself does not need TLS: it needs an OpenPGP signature check on InRelease (RSA and
Ed25519 verification plus SHA-256), which is a subset of the table above.

## 5. The prototypes

All code is new, written for this study, under `boot/net-proto/` and `tools/net-proto/`.
`boot/host.mjs`, the kernel and the libc are not changed.

### 5.1 How to run

```sh
make B=build-net PROGS="sh echo cat ls" dist          # default build, few programs
make -f tools/net-proto/proto.mk B=build-net           # adds /bin/netproto, makes build-net/net/dist
node tools/net-proto/run-proto.mjs --build=build-net \
  --cmd='netproto fetch https://files.pythonhosted.org/packages/.../numpy-2.5.5-....whl -r 0-10485759' \
  --cmd='netproto http deb.debian.org 80 /debian/dists/bookworm/Release' \
  --cmd='netproto tls github.com' \
  --cmd='netproto fetch http://127.0.0.1:{PROXY}/deb.debian.org/debian/dists/bookworm/Release'
```

`run-proto.mjs` starts on 127.0.0.1 only: a static server for the dist folder (plus
`/blob/N`, N deterministic bytes with CORS), a plain HTTP server, the relay and the mirror
proxy; opens `net-proto/test.html` in headless Chromium; types the commands into a UC.OS
shell; prints what the OS printed; stops everything. `--relay-private` lets the relay reach
127.0.0.1 for local measurements. Each run is under 60 seconds. The relay and the proxy
also run alone: `node tools/net-proto/relay.mjs [--port=41080] [--origins=...] [--ports=...]`,
`node tools/net-proto/mirror-proxy.mjs [--port=41081]`.

### 5.2 What is in it

- `tools/net-proto/netproto.c`: the C test program. `fetch URL [-r A-B] [-o FILE]`,
  `http HOST PORT PATH [-r A-B]` (HTTP/1.1 written by hand over a relayed TCP stream),
  `tls HOST [PORT]` (a TLS 1.3 ClientHello built by hand, x25519, SNI; parses the
  ServerHello). It exports `ucos_net`, which tells the extension to load it.
- `boot/net-proto/net-ext.mjs`: the host extension, passed as `extend` to `boot()`. For a
  module that exports `ucos_net` it does the steps of `host.mjs`'s `start()` itself
  (instantiate with its own `syscall` and `block`, attach a copy shim from
  `boot/worker-proto/wasm.mjs`) and registers the process in `host.mjs`'s process map, so
  `host.wake` and `host.reap` still work. Other programs are started by `host.mjs` untouched.
  Its `syscall` import calls the kernel's `syscall_pid` directly, except numbers 600 to 619:

  | Nr | Prototype call | Waits? |
  |---|---|---|
  | 600 | `fetch(req, len) -> h`, req = `"METHOD URL\nName: value\n..."` | no |
  | 601 | `status(h, buf, cap) -> HTTP status`, buf gets final URL and headers | until headers |
  | 602 | `read(h, buf, len) -> n`, 0 at the end | until bytes |
  | 603 | `close(h)` | no |
  | 610 | `tcp_connect(host, len, port) -> h` | no |
  | 611 | `tcp_wait(h) -> 0 or -errno` | until connected or refused |
  | 612 | `tcp_send(h, buf, len) -> n` | while the relay's flow-control credit is 0 |
  | 613 | `tcp_recv(h, buf, len) -> n`, 0 at the end | until bytes |
  | 614 | `tcp_close(h)` | no |

  A call that must wait returns -ERESTARTSYS; the libc wrapper calls `block()`; the
  extension's `block()` parks the stack exactly as `host.mjs` does, and a network event
  resumes it (or, if the event came first, `block()` returns at once). The call then runs
  again from the start. These numbers and this interface are a prototype, not a proposal
  for the ABI.
- `boot/net-proto/wisp.mjs` and `tools/net-proto/relay.mjs`: a client and a server for a
  multiplexed TCP relay over one WebSocket, framed as in Wisp version 1, written from the
  specification. The server's WebSocket layer (RFC 6455 handshake and framing) is written
  here too. The relay refuses port 25 and private, loopback, link-local (including
  169.254.169.254), CGNAT and IPv6 ULA addresses, checks the address after resolving the
  name and connects to that same address (so a DNS answer cannot change between check and
  connect), and has optional Origin and port allow-lists. Interoperability with other Wisp
  servers or clients was not tested.
- `tools/net-proto/mirror-proxy.mjs`: the narrow proxy. Allow-list of host and path prefix
  (Debian, Ubuntu, GitHub, GitLab, Codeberg, GNU, kernel.org); GET and HEAD, plus POST to
  `.../git-upload-pack` with the git content type; passes only Range, Accept, Git-Protocol
  and Content-Type upstream; follows a redirect only if the target is on the list too.

### 5.3 What the runs proved [tested]

All in Chromium 158 headless, page origin http://127.0.0.1, load average 3.6 to 5.1 on a
shared laptop. Throughput figures from the program: bytes divided by the time from response
headers to the last byte. Single samples unless a range is given; internet figures vary.

| Run | Result |
|---|---|
| fetch route, local, 1 KiB | headers after 9.0 ms (first call), 2.6 ms (second); whole call 10.7 / 3.4 ms; hash matches |
| fetch route, local, 10 MiB | 40.4 to 54.7 ms per call, 208 to 286 MB/s (3 runs); hash matches |
| fetch route, files.pythonhosted.org, 1 KiB range | 99.9 ms first (new TLS connection), 12.9 ms second |
| fetch route, files.pythonhosted.org, 10 MiB range | 654.6 ms, 16.4 MB/s |
| fetch route, deb.debian.org | refused by the browser (no CORS); the program gets error 111 and cannot tell why (CORS, DNS, TLS and network errors look the same to a page) |
| fetch route, mirrors.sdu.edu.cn Release (149,266 B) | 2,189 ms; same hash as the copy fetched through the relay from deb.debian.org |
| relay, local plain HTTP, 1 KiB | connect 9.4 ms first, 1.1 to 2.3 ms after; response 1.7 to 3.6 ms |
| relay, local plain HTTP, 10 MiB | 89.0 to 101.5 ms, 103 to 118 MB/s (3 runs); hash matches |
| relay, deb.debian.org:80, 1 KiB range | connect 13.0 ms, response 9.8 ms |
| relay, deb.debian.org:80, Release (149,266 B) | 28.5 ms after connect, 5.3 MB/s |
| relay, deb.debian.org:80, 10 MiB range of Contents-amd64.gz | 369 ms, 28.4 MB/s |
| relay, TLS 1.3 ClientHello to deb.debian.org:443 | ServerHello in 6.8 ms: suite 0x1301, version 0x0304, group x25519 |
| relay, TLS 1.3 ClientHello to github.com:443 | ServerHello in 41.4 ms: suite 0x1301, version 0x0304, group x25519 |
| relay refusals | 127.0.0.1, localhost, 10.0.0.1, 169.254.169.254 and port 25 all refused (-13) |
| mirror proxy, deb.debian.org Release | 120 ms, same hash as above |
| mirror proxy, 10 MiB range of Contents-amd64.gz | 478 ms, 24.3 MB/s, same hash as through the relay |
| mirror proxy, github.com info/refs for octocat/Hello-World | 269,965 B in 496 ms, content type application/x-git-upload-pack-advertisement |
| mirror proxy, GitHub release asset (302 to release-assets.githubusercontent.com) | 1,760 B in 232 ms |
| mirror proxy, example.org | 403 |

Caveats:
- The relay and the proxy ran on the same laptop as the browser. A deployed one adds the
  round trip from the user to it on every connection, and its own bandwidth.
- A local 10 MiB costs about 573 parks for 10 transfers: the park-and-retry path works for
  bulk data but each chunk is a JavaScript round trip. Not profiled further.
- One 12-command run hung at its last command while the machine's /tmp was out of quota;
  it did not happen again in two reruns of the same commands.
- Not tested: POST of git-upload-pack through the proxy (no git client exists in this tree),
  Firefox and Safari, a deployed relay, many simultaneous users, long-lived connections.

## 6. Where an endpoint could run

| Host | WebSocket in | Outbound TCP | Limits that matter | Terms on proxies |
|---|---|---|---|---|
| Cloudflare Workers | yes | `connect()` from `cloudflare:sockets`; blocked: Cloudflare IPs, localhost, private IPs, port 25 | Free: 100,000 requests a day, 10 ms CPU per request, 6 simultaneous outgoing connections; no wall-clock limit while the client stays connected; runtime updates end WebSockets after up to 20 minutes | Self-serve agreement 2.2.1(j): may not "use the Services to provide a virtual private network or other similar proxy services" |
| Deno Deploy | yes | `Deno.connect`, but connecting to port 443 without terminating TLS "is prohibited" | not read in detail | AUP: "Forward proxy" and "VPN" not acceptable; "Reverse proxy" acceptable |
| Vercel Functions | yes (public beta) | Node runtime (not tested) | a connection closes at the function's maximum duration | AUP: may not "Scrape, proxy, act as a VPN" |
| Fly.io | yes (a VM) | yes (a VM) | pricing not read | AUP forbids "Spamming (sending, proxying, or serving spam content)" and "Security testing (network or application scanning ...)"; no general ban on proxies found |
| Netlify Functions | not read | not read | | not read |
| A VPS (any provider) | yes | yes | the operator runs and patches it | provider-specific; Hetzner's policy page links product pages that were not read |
| The static host that serves UC.OS | no | no | can serve files with CORS headers | a mirror of the needed suites is static content |

Sources [read]: https://developers.cloudflare.com/workers/runtime-apis/tcp-sockets/,
https://developers.cloudflare.com/workers/platform/limits/, https://www.cloudflare.com/terms/,
https://docs.deno.com/deploy/acceptable_use_policy/, https://docs.deno.com/deploy/manual/pricing-and-limits,
https://vercel.com/guides/do-vercel-serverless-functions-support-websocket-connections,
https://vercel.com/legal/acceptable-use-policy, https://fly.io/legal/acceptable-use-policy/.
Whether 10 ms of CPU per request covers a long-lived WebSocket relay on Cloudflare's free
plan was not found in the documentation; Durable Objects reset the CPU budget per incoming
message (https://developers.cloudflare.com/durable-objects/platform/limits/).

What each hosting choice makes possible [estimate]:
- **Static host only:** shape A, plus a self-hosted mirror subset served with CORS headers.
  Size of Debian trixie main for amd64 (arch-specific plus `all` packages):
  68,829 packages, 120.0 GB; trixie main sources: 100.6 GB [tested: sums of the Size fields
  of Packages.xz and Sources.xz from deb.debian.org]. The whole Debian archive is 5,483 GB;
  amd64 891 GB across all suites (https://www.debian.org/mirror/size). A mirror only of the
  packages UC.OS can use would be far smaller, but which ones is not known yet.
- **A serverless platform:** shape B fits ("reverse proxy" style, allow-listed). Shapes C
  and D are general proxies, which the terms of Cloudflare, Deno and Vercel forbid as quoted.
- **A VPS or the club's own machine:** any shape, with the operator's own policy.

Moving the relay prototype to a platform [estimate]: on Cloudflare the WebSocket server part
disappears (`new WebSocketPair()`), and `net.connect` becomes `connect({hostname, port})`; the
private-address check must use the address the platform resolves, which `connect()` does
not expose (the platform's own block of private IPs then matters). On Deno, `Deno.upgradeWebSocket`
and `Deno.connect`, with the port-443 rule above making TLS-in-the-OS through it impossible.
On a VPS, `relay.mjs` runs as it is behind a TLS terminator (the page needs `wss://`).

## 7. Safety: running an endpoint without it becoming an open proxy

### 7.1 What open-proxy abuse looks like, from comparable services [read]

- **cors-anywhere's public demo.** "Abuse has become so common that the platform where the
  demo is hosted (Heroku) has asked me to shut down the server." From 2021-02-01 it is
  opt-in: a visitor completes a challenge on the demo page to unlock it for their browser,
  50 requests an hour, and access is revoked "1-2 times per day"
  (https://github.com/Rob--W/cors-anywhere/issues/301).
- **corsproxy.io.** Free only for "localhost and other development origins", up to 10,000
  requests and 1 GB a month; "Production domains use a paid plan" (https://corsproxy.io/).
- **isomorphic-git's cors-proxy**, the precedent for git in a browser: it "blocks requests
  that don't look like valid git requests"; the public instance is sponsored by Clever Cloud
  (https://github.com/isomorphic-git/cors-proxy).
- **WebVM** avoided running a proxy because it would make the operators responsible for
  users' traffic, and made each user bring a Tailscale account and exit node (section 4.1).
- **Tor exits**, the best-documented case: "Exit relays have the greatest legal exposure and
  liability of all the relays"; "Any abuse complaints about the exit will go directly to
  you"; do not run one from home (https://community.torproject.org/relay/types-of-relays/).
  The complaint templates cover comment and forum spam, webmail spam relays, DoS and
  scraping, SSH and web-login brute force, PHP webshell, XSS and SQL-injection attempts,
  e-commerce fraud and hacked-account access
  (https://community.torproject.org/relay/community-resources/tor-abuse-templates/).

### 7.2 Each control: what it stops, what it does not

| Control | Stops | Does not stop | Cost in usability |
|---|---|---|---|
| Destination allow-list (host + path prefix) | almost all abuse: the endpoint can only fetch archive files and git repositories | abuse of the listed hosts themselves (hammering a mirror; downloading anything hosted on github.com, which hosts arbitrary content, including malware) | anything not listed fails; someone must maintain the list; redirects must be checked per hop (GitHub release assets go to release-assets.githubusercontent.com; snapshot.debian.org to /file/...; ftpmirror.gnu.org to a random mirror) [tested]; CDNs change names |
| Method and shape rules (GET/HEAD; git-upload-pack POST only with its content type) | posting to forms, login brute force, spam through web forms | reading anything on allowed hosts | none for apt, downloads, clone; push is impossible |
| Ports only 80 and 443 (relay) | mail spam (25, 465, 587), SSH brute force (22), most scanning of services | web attacks (XSS, SQL injection, credential stuffing) over 443, DDoS on web servers | breaks ssh, git://, IRC, anything else |
| Block private, loopback, link-local, metadata and CGNAT ranges (after resolution) | server-side request forgery into the operator's network and cloud metadata (169.254.169.254) | nothing outside them | none; DNS rebinding is handled only if the address checked is the one connected to (the prototype does this) [tested] |
| HTTP-aware proxy (shape B) vs opaque relay (shapes C, D) | B can enforce method, size, rate and path; the operator can see abuse | B sees all user data; C/D cannot inspect inside TLS, so only host, port, volume and timing can be policed | B needs nothing in the OS; C/D need TLS in the OS for privacy |
| Rate, bandwidth and connection quotas per client | floods, bulk scraping, large-scale scanning from one client | a botnet or many IP addresses; one client staying under the limit | slow apt for heavy users; a "client" is an IP (shared at 42: many students behind one address) unless users log in |
| Origin check on the WebSocket or fetch | use from other web pages in a browser | any non-browser client: curl or a script sends any Origin header it likes | none |
| Bot check (Cloudflare Turnstile, "can be embedded into any website without sending traffic through Cloudflare", https://developers.cloudflare.com/turnstile/) or proof of work | cheap automated use | paid CAPTCHA farms, determined attackers; proof of work only raises cost per session | a challenge, sometimes visible; Turnstile's price was not read |
| Authentication (login, invite, token) | anonymous abuse; gives accountability, per-user quotas, revocation | abuse by a member, a stolen token | users must log in; someone runs the login service |
| Logging | lets the operator answer complaints and revoke users | nothing by itself | privacy: an IP address is personal data when the operator can identify the user through legal means (CJEU C-582/14, Breyer, https://www.insideprivacy.com/international/cjeu-confirms-dynamic-ip-addresses-to-be-personal-data/); logs must be minimised and kept only as long as justified under GDPR |

Legal position [read, not legal advice]: in the EU, a provider that only transmits
information is not liable for it if it does not initiate the transmission, select the
receiver, or select or modify the information ("mere conduit", Digital Services Act,
Regulation (EU) 2022/2065, article 4; text summarised at
https://www.springlex.eu/en/packages/dsa/dsa-regulation/article-4/). This does not stop
abuse complaints, a host's terms of service, or a platform shutting the service down, which
is what happened to cors-anywhere. A lawyer was not consulted.

### 7.3 Authentication: "log in with 42"

[read, partly from secondary sources, because 42's API guides need a 42 login:
`https://api.intra.42.fr/apidoc/guides/web_application_flow` redirects to
`signin.intra.42.fr` when fetched without one]
- 42's intra API is an OAuth 2 provider. The web application flow sends the user to
  `https://api.intra.42.fr/oauth/authorize` with `client_id`, `redirect_uri` (must match the
  registered one), `response_type=code`, `scope=public` and `state`; the application then
  exchanges the code for a token and can read `/v2/me` (login, campus). Applications are
  registered by a logged-in 42 user; the getting-started guide mentions application tiers
  that raise the rate limit (search result summaries of
  https://api.intra.42.fr/apidoc/guides/getting_started and
  https://api.intra.42.fr/apidoc/guides/web_application_flow, and the 42-school provider in
  @auth/core). Rate-limit numbers were not found in a public source.
What a gate would take [estimate]:
- A small server-side component holds the OAuth client secret (it cannot live in the page),
  does the code exchange, and issues a short-lived signed token (an HMAC over login and
  expiry). The relay or proxy checks the token on each WebSocket upgrade or request. About
  100 to 200 lines plus the endpoint itself. It runs on the same host as the endpoint.
- It gives: a known 42 login per connection, per-user quotas, revocation of one user, and an
  answer to an abuse complaint. It needs: the club to register a 42 application (an owner
  decision, and 42's rules for applications apply), and a privacy note for users.
- Without logging in, a guest sees shapes A and B (if B is public), and the rest fails
  with a message saying why.
Generic alternatives: invite codes or tokens issued by the club (no 42 dependency, manual
work, tokens get shared); a GitHub login (any GitHub user, not only 42).

### 7.4 Tiers, as the owner sketched them [estimate]

| Tier | Who | What they reach | Endpoint |
|---|---|---|---|
| 0 | everyone, no endpoint | the hosts readable with CORS (section 2) | none (shape A) |
| 1 | everyone, anonymous | tier 0 plus allow-listed archives and source hosts, read-only, rate-limited per IP | narrow proxy (shape B) |
| 2 | authenticated members (42 login or club token) | wider access under per-user quotas: either a wider allow-list (shape B) or a relay limited to ports 80 and 443 (shape D) | proxy or relay with token check |
| 3 | anyone who wants unrestricted access | whatever their own relay allows | **bring your own relay**: the user runs the same relay under their own name and types its `wss://` address into UC.OS |

Bring your own relay [estimate, not tested on any platform]:
- Smallest form: one file. `tools/net-proto/relay.mjs` is 148 lines and needs only Node. On a
  machine with a public https name it is one command behind a TLS terminator. A Cloudflare
  Worker or Deno version would be one file of a similar size, deployed with one CLI command
  from the user's own account.
- Terms: the quoted terms of Cloudflare (2.2.1(j)), Deno ("Forward proxy", and no raw
  connections to port 443) and Vercel ("proxy, act as a VPN") forbid general proxies even
  for one user, as worded. A user's own VPS or home machine is the route that does not
  conflict with a platform's terms; it needs a public `wss://` address with a valid
  certificate, because an https page cannot open `ws://` [tested: from https://example.com,
  `new WebSocket('ws://deb.debian.org/')` throws SecurityError "An insecure WebSocket
  connection may not be initiated from a page loaded over HTTPS"].
- A helper on the user's own computer (`node relay.mjs` on localhost) is reachable from the
  public UC.OS page only after the Local Network Access permission prompt (Chrome 142+)
  [tested: refused without the permission], and it is an installation.
- A volunteer's helper reached over WebRTC: real (a WebRTC data channel to a peer that runs
  a small program which opens TCP connections), but it needs a signalling server, and the
  volunteer becomes the exit with all of 7.1's exposure. A second browser on the same LAN
  cannot help: it has no sockets either [tested section 3].

### 7.5 What the operator sees, by design [estimate]

| | Shape A | Shape B (proxy) | Shape D (relay), TLS in the OS | Shape D, plain http (apt today) |
|---|---|---|---|---|
| destination host | no | yes | yes | yes |
| URLs, headers | no | yes | no | yes (on the wire) |
| content | no | yes | no | yes |
| volume, timing | no | yes | yes | yes |

### 7.6 Can anonymous users have unrestricted access safely?

No, and this follows from the definitions rather than from a lack of options [estimate,
reasoning]: an endpoint that opens connections to destinations chosen by a client, for any
client, is an open proxy. Every control in 7.2 does one of three things: it narrows what can
be reached (allow-list, ports, methods), it narrows who can use it (login, token, invite),
or it raises the cost of abuse without bounding it (rate limits, bot checks, proof of work,
Origin checks that non-browser clients can fake). Unrestricted plus anonymous leaves only
the third kind, and the evidence in 7.1 (cors-anywhere shut down by its host; corsproxy.io
charging for production; Tor exits drawing complaints) is what that looks like in practice.
No counter-example was found.

### 7.7 Summary table [estimate]

| Design | Who can use it | Reaches | Operator sees | Residual abuse | Running cost | Build effort |
|---|---|---|---|---|---|---|
| A. Page fetch only | everyone | CORS hosts (section 2) | nothing | none for the project | none | prototype done; a `curl`/`wget` on top of call 600 |
| A'. Self-hosted mirror with CORS | everyone | the mirrored packages only | requests for files | none | storage and bandwidth for a subset of 120 GB (trixie main amd64) | a sync job and a static host |
| B. Narrow proxy | everyone or members | allow-listed archives and source hosts | everything (TLS ends there) | misuse of allowed hosts; bandwidth | small: allow-listed, cacheable | prototype done (92 lines); production needs caching, quotas, monitoring |
| D. Relay, members only (80/443) | authenticated members | any web server | destinations, volume | web attacks by a member; stolen tokens | bandwidth of all members | prototype done (148 + 105 lines); login service; TLS in the OS (about 7,000 to 8,000 lines) for privacy |
| D. Relay, open | everyone | anything | destinations, volume | open proxy (7.6) | unbounded | same as above |
| Bring your own relay | users who set it up | what their relay allows | the user is the operator | the user's responsibility | the user's | the relay file plus deployment notes |
| E. Tunnelled IP | members or BYO | everything incl. UDP | as D | as D | as D | a TCP/IP stack in the OS plus NAT on the server: the largest |

## 8. How the pieces fit the OS

Interfaces the colleague's stack would need from the host [estimate]:

| Design | Host interface | What uses it |
|---|---|---|
| A, B (fetch) | URL fetch: start(method, URL, headers, body) -> handle; status and headers; read body; close (calls 600 to 603 here). Limits a page imposes: no Cookie, Host or other forbidden headers; redirects are followed (or opaque); compressed bodies arrive decompressed; errors carry no reason | a `curl`/`wget` for http(s) URLs; apt (it runs `curl -fsSL -o FILE URL`, `libpkg/fetch.c` in the pkg stream); git over smart HTTP through B |
| C, D (relay) | stream sockets: connect(host, port) -> handle; wait; send; recv; close (610 to 614 here). For `poll`/`select` on these, the kernel must know when data arrives: either the kernel owns the socket object and the host calls a new kernel export on each event (the kernel then wakes its wait queue), or each blocking call is answered by the host as in this prototype (no `ppoll` integration) | the colleague's sockets, curl/wget/git with TLS in the OS, ssh |
| E (IP tunnel) | frames: send_frame(buf, len); a received-frame event; the TCP/IP stack lives in the OS | everything |
| DNS | DoH through call 600 (tested readable from a page), or the relay resolves names itself (it does in shape D: CONNECT carries a host name) | resolver in libc |

What the page must be served with:
- https for any public deployment (mixed content blocks http fetches and ws:// from an https
  page) [tested, both]. A relay must then be `wss://`.
- If the page sets a Content-Security-Policy, `connect-src` must list the relay, the proxy
  and the CORS hosts.
- The cross-origin isolation headers (COOP/COEP) used by the Worker prototype are not needed
  for any route here; with `require-corp`, CORS-mode fetches still work.
- Under Chrome 142+, a relay or proxy on a private or loopback address can be used by the
  public page only after the user grants the Local Network Access permission [tested: refused].

Offline: the fetch route returns an error at once (error 111 in the prototype; the reason is
not visible to the page); the relay route returns EHOSTUNREACH if no relay is configured or
it cannot be reached. Nothing is cached unless the OS caches it (apt's cache in the VFS;
persistence is in progress in the vfs stream).

## 9. Decisions for the owners

1. **Which tiers exist** (7.4): 0 only; 0 and 1; 0, 1 and 2; any of these plus 3.
2. **Shape of the endpoint, if any:** narrow proxy (B), relay (D), both, or a mirror (A').
3. **Where TLS ends:** in the OS (write a TLS 1.3 client, about 7,000 to 8,000 lines, relay
   sees no content), or at a proxy (no OS work, the operator sees everything).
4. **Who may use wider access:** 42 login (needs a registered 42 application), club tokens,
   GitHub login, or nobody.
5. **Hosting** (still open in DECISIONS.md), now with each platform's proxy terms (section 6).
6. **The relay wire protocol:** Wisp-compatible (as prototyped; reuse of existing servers
   possible but not tested) or a protocol of our own.
7. **mirrors.sdu.edu.cn:** whether a default apt source may point at a third-party mirror
   abroad because it happens to send CORS headers.
8. **OpenPGP checks in apt** before any proxy or third-party mirror is used (section 2).
9. **The private call numbers and the host interface** for the colleague's stack (section 8):
   the prototype's numbers are placeholders.

## 10. Files of this study

| File | What |
|---|---|
| `docs/NETWORK-ACCESS.md` | this document |
| `tools/net-proto/endpoints.txt` | the endpoint list |
| `tools/net-proto/survey.sh` | curl survey with Origin, redirect by redirect |
| `tools/net-proto/survey-page.mjs` | the same from a page in Chromium |
| `tools/net-proto/api-probe.mjs` | browser API tests (section 3) |
| `tools/net-proto/cdp.mjs` | minimal Chromium driver (profile in `build-net/chromium-profile`, not /tmp) |
| `tools/net-proto/netproto.c` | test program for UC.OS |
| `tools/net-proto/proto.mk` | builds it into `$(B)/net/` |
| `tools/net-proto/run-proto.mjs` | one-command runner |
| `tools/net-proto/relay.mjs` | TCP relay (WebSocket + Wisp v1 framing) |
| `tools/net-proto/mirror-proxy.mjs` | allow-listed CORS proxy |
| `boot/net-proto/net-ext.mjs` | host extension: calls 600 to 614 |
| `boot/net-proto/wisp.mjs` | relay client |
| `boot/net-proto/test.html`, `test.mjs` | test page |
