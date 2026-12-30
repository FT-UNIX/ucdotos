// SPDX-License-Identifier: GPL-2.0-or-later
// What a web page can read, tested from a real page in headless Chromium.
// For each endpoint of endpoints.txt (optionally one group), the page runs five fetches:
//   get    mode cors, credentials omit, plain GET (reads at most 64 KiB, then cancels)
//   range  as get, with "Range: bytes=0-1023"
//   head   mode cors, HEAD
//   cred   mode cors, credentials include
//   nocors mode no-cors (opaque: nothing readable)
// and reports type, status, redirect, readable header names and readable byte count.
//
//   node tools/net-proto/survey-page.mjs [--origin=local|https://example.com/] [--group=debian] [--json]
// "local" serves a blank page on 127.0.0.1 (a secure context, but http, so no mixed-content rule).
import fs from 'node:fs';
import http from 'node:http';
import { openBrowser } from './cdp.mjs';

const args = process.argv.slice(2);
const opt = (n, d) => { const a = args.find((x) => x.startsWith(`--${n}=`)); return a ? a.slice(n.length + 3) : d; };
const here = new URL('.', import.meta.url).pathname;
const group = opt('group', null);
const list = fs.readFileSync(here + 'endpoints.txt', 'utf8').split('\n').filter((l) => l.trim() && !l.startsWith('#'))
  .map((l) => l.split('|').map((s) => s.trim())).filter(([g]) => !group || group.split(',').includes(g));

let server = null, origin = opt('origin', 'local');
if (origin === 'local') {
  server = http.createServer((q, s) => { s.writeHead(200, { 'content-type': 'text/html' }); s.end('<!doctype html><title>blank</title>'); });
  await new Promise((r) => server.listen(0, '127.0.0.1', r));
  origin = `http://127.0.0.1:${server.address().port}/`;
}

const probe = `async (url) => {
  const out = {};
  const read = async (r, max = 65536) => { let n = 0; const rd = r.body.getReader();
    while (n < max) { const { done, value } = await rd.read(); if (done) break; n += value.length; }
    rd.cancel().catch(() => {}); return n; };
  const t = async (name, init, doRead = true) => {
    const ac = new AbortController(); const tm = setTimeout(() => ac.abort(), 9000);
    try {
      const r = await fetch(url, { cache: 'no-store', signal: ac.signal, ...init });
      out[name] = { type: r.type, status: r.status, redirected: r.redirected, final: r.url === url ? '' : r.url,
        headers: [...r.headers.keys()], bytes: doRead && r.type !== 'opaque' && r.body ? await read(r) : null };
    } catch (e) { out[name] = { error: String(e.message || e) }; }
    clearTimeout(tm);
  };
  await t('get', { mode: 'cors', credentials: 'omit' });
  await t('range', { mode: 'cors', credentials: 'omit', headers: { Range: 'bytes=0-1023' } });
  await t('head', { method: 'HEAD', mode: 'cors', credentials: 'omit' }, false);
  await t('cred', { mode: 'cors', credentials: 'include' });
  await t('nocors', { mode: 'no-cors', credentials: 'omit' }, false);
  return out;
}`;

const b = await openBrowser();
await b.go(origin);
const ua = await b.eval('navigator.userAgent');
const results = await b.eval(`(async () => { const probe = ${probe}; const urls = ${JSON.stringify(list.map((x) => x[2]))};
  const res = new Array(urls.length); let i = 0;
  await Promise.all(Array.from({ length: 6 }, async () => { while (i < urls.length) { const k = i++; res[k] = await probe(urls[k]); } }));
  return res; })()`, 58000);
const log = b.clearLog();
await b.close();
if (server) server.close();

const brief = (r) => r.error ? 'ERR' : r.type === 'opaque' ? `opaque` : `${r.status}${r.redirected ? '(redir)' : ''} ${r.bytes ?? ''}B`;
if (args.includes('--json')) { console.log(JSON.stringify({ origin, ua, list, results, log }, null, 1)); process.exit(0); }
console.log(`# page origin ${origin}\n# ${ua}`);
console.log('group | endpoint | get | range | head | cred | nocors | readable headers (get)');
list.forEach(([g, label], k) => {
  const r = results[k];
  console.log(`${g} | ${label} | ${brief(r.get)} | ${brief(r.range)} | ${brief(r.head)} | ${brief(r.cred)} | ${brief(r.nocors)} | ${r.get.headers ? r.get.headers.join(',') : ''}`);
});
console.log('\n# browser log (why requests were refused)');
const seen = new Set();
for (const l of log) {
  const m = l.match(/Access to fetch at '([^']+)' from origin '[^']+' has been blocked by CORS policy: (.*)/) ||
    l.match(/Mixed Content: .*?requested an insecure resource '([^']+)'\. (.*)/);
  const key = m ? m[1].slice(0, 90) + ' : ' + m[2].replace(/ Have the server.*| If an opaque.*/, '') : l.includes('ERR_FAILED') ? null : l.slice(0, 300);
  if (key && !seen.has(key)) { seen.add(key); console.log(key); }
}
