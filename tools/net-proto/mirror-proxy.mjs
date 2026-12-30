// SPDX-License-Identifier: GPL-2.0-or-later
// Network study prototype (docs/NETWORK-ACCESS.md): the narrow endpoint. A read-only HTTP
// proxy that adds CORS headers, limited by an allow-list to package mirrors and source
// hosts, so a page can read them with fetch(). It terminates TLS (it fetches over https
// itself), so it sees every URL and every byte, but nothing in the OS has to change: the
// URL-fetch interface (boot/net-proto/net-ext.mjs, call 600) is enough.
//
//   node tools/net-proto/mirror-proxy.mjs [--port=41081] [--origin=*]
//   GET http://127.0.0.1:41081/<host>/<path>   ->  GET https://<host>/<path>
//
// Rules (prototype form of what a public instance would enforce):
//   - host and path prefix must match ALLOW below; anything else is 403
//   - GET and HEAD only, plus POST to .../git-upload-pack with the git content type
//     (that is what `git clone` over smart HTTP needs); no cookies, no credentials forwarded
//   - only Range, Accept, Git-Protocol and Content-Type are passed upstream
//   - redirects are followed only when the target is allow-listed too (checked per hop)
//   - responses larger than MAX_BYTES are cut off; one request at a time per upstream fetch
// Listens on 127.0.0.1 only. It can also be imported: startMirrorProxy(options).
import http from 'node:http';

export const ALLOW = [
  // Debian and Ubuntu archives (apt)
  ['deb.debian.org', '/'], ['security.debian.org', '/'], ['snapshot.debian.org', '/'],
  ['archive.ubuntu.com', '/ubuntu/'], ['security.ubuntu.com', '/ubuntu/'], ['ports.ubuntu.com', '/ubuntu-ports/'],
  // source hosts (curl/wget of release tarballs, git clone over smart HTTP)
  ['github.com', '/'], ['codeload.github.com', '/'], ['objects.githubusercontent.com', '/'], ['release-assets.githubusercontent.com', '/'],
  ['gitlab.com', '/'], ['codeberg.org', '/'], ['ftp.gnu.org', '/gnu/'], ['cdn.kernel.org', '/pub/'], ['git.kernel.org', '/pub/scm/'],
];
const MAX_BYTES = 2 ** 31 - 1;
const PASS = ['range', 'accept', 'git-protocol', 'content-type'];
const allowed = (u) => u.protocol === 'https:' && !u.port && ALLOW.some(([h, p]) => u.hostname === h && u.pathname.startsWith(p));

export function startMirrorProxy({ port = 41081, origin = '*', quiet = false } = {}) {
  const stats = { requests: 0, refused: 0, bytes: 0 };
  const log = (s) => { if (!quiet) process.stderr.write(`[mirror-proxy] ${s}\n`); };
  const cors = { 'access-control-allow-origin': origin, 'access-control-expose-headers': 'content-length, content-range, content-type, etag, last-modified, location' };
  const server = http.createServer(async (q, s) => {
    stats.requests++;
    if (q.method === 'OPTIONS') {   // preflight: only what the rules above allow
      s.writeHead(204, { ...cors, 'access-control-allow-methods': 'GET, HEAD, POST', 'access-control-allow-headers': 'range, git-protocol, content-type', 'access-control-max-age': '86400' });
      s.end(); return;
    }
    let url;
    try { url = new URL('https://' + q.url.slice(1)); } catch { s.writeHead(400, cors); s.end(); return; }
    const gitPost = q.method === 'POST' && url.pathname.endsWith('/git-upload-pack') && q.headers['content-type'] === 'application/x-git-upload-pack-request';
    if (!allowed(url) || !(q.method === 'GET' || q.method === 'HEAD' || gitPost)) {
      stats.refused++; log(`refused ${q.method} ${url.href}`);
      s.writeHead(403, { ...cors, 'content-type': 'text/plain' }); s.end('not on the allow-list\n'); return;
    }
    const headers = { 'user-agent': 'generic-test-client/1.0', 'accept-encoding': 'identity' };
    for (const h of PASS) if (q.headers[h]) headers[h] = q.headers[h];
    let body;
    if (gitPost) { const parts = []; for await (const c of q) parts.push(c); body = Buffer.concat(parts); }
    try {
      let r, hops = 0;
      for (;;) {
        r = await fetch(url, { method: q.method, headers, body, redirect: 'manual' });
        const loc = r.headers.get('location');
        if (r.status >= 300 && r.status < 400 && loc && hops++ < 5) {
          const next = new URL(loc, url);
          if (!allowed(next)) { stats.refused++; log(`refused redirect to ${next.href}`); s.writeHead(403, cors); s.end('redirect target not on the allow-list\n'); return; }
          url = next; continue;
        }
        break;
      }
      const out = { ...cors };
      for (const h of ['content-type', 'content-length', 'content-range', 'etag', 'last-modified', 'cache-control', 'accept-ranges']) { const v = r.headers.get(h); if (v) out[h] = v; }
      s.writeHead(r.status, out);
      if (!r.body || q.method === 'HEAD') { s.end(); return; }
      let n = 0;
      for await (const chunk of r.body) {
        n += chunk.length;
        if (n > MAX_BYTES) break;
        if (!s.write(chunk)) await new Promise((res) => s.once('drain', res));
      }
      stats.bytes += n;
      s.end();
    } catch (e) {
      if (!s.headersSent) { s.writeHead(502, cors); s.end('upstream failed\n'); } else s.destroy();
    }
  });
  return new Promise((resolve) => server.listen(port, '127.0.0.1', () => {
    log(`listening on http://127.0.0.1:${server.address().port}/`);
    resolve({ port: server.address().port, stats, close: () => new Promise((r) => { server.close(r); server.closeAllConnections?.(); }) });
  }));
}

if (import.meta.url === `file://${process.argv[1]}`) {
  const args = process.argv.slice(2);
  const opt = (n, d) => { const a = args.find((x) => x.startsWith(`--${n}=`)); return a ? a.slice(n.length + 3) : d; };
  await startMirrorProxy({ port: Number(opt('port', 41081)), origin: opt('origin', '*') });
}
