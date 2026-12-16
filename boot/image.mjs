// SPDX-License-Identifier: GPL-2.0-or-later
// Lazy boot image (prototype, measurements only): where the image's bytes come from when the
// kernel does not hold the archive (kernel/image.c). An image source is
//   { size, index, read(off, len) -> Promise<Uint8Array>, readSync?(dst, at, off, len) }
// index is the archive's headers without the file data (the format is described in
// kernel/image.c). The sources: a file under Node, bytes in memory, a Blob, HTTP Range
// requests.

// Files the kernel reads by itself, with nobody to park: their data stays in the index.
const WHOLE = new Set(['etc/remote-files', 'etc/ucos/persist.conf',
  'home/user/.config/ucos/theme', 'home/user/.config/wm/wm.uconf', 'home/user/.config/bar/bar.uconf',
  'home/user/.config/launcher/launcher.uconf', 'home/user/.config/term/term.uconf', 'home/user/.config/fetch/fetch.uconf']);
const dec = new TextDecoder();
const octal = (b, o, n) => { let v = 0; for (let k = o; k < o + n && b[k] >= 48 && b[k] <= 55; k++) v = v * 8 + (b[k] - 48); return v; };
const cstr = (b, o, n) => { let e = o; while (e < o + n && b[e]) e++; return dec.decode(b.subarray(o, e)); };
const pad = (n) => (n + 511) & ~511;
const headerName = (h) => ((h[345] ? cstr(h, 345, 155) + '/' : '') + cstr(h, 0, 100)).replace(/^(\.\/)+/, '');

// Walk the archive through read(off, len) (which may answer at once or with a Promise) and
// make the index. Reads go through a small window, so a file's data is never read.
export async function makeIndex(read, size) {
  const WIN = 16384;
  let win = null, winOff = 0;
  const get = async (off, len) => {
    if (!win || off < winOff || off + len > winOff + win.length) {
      winOff = off;
      win = await read(off, Math.min(Math.max(len, WIN), size - off));
    }
    return win.subarray(off - winOff, off - winOff + len);
  };
  const parts = [];
  for (let off = 0; off + 512 <= size;) {
    const h = (await get(off, 512)).slice();
    if (!h[0]) break;
    const fsize = octal(h, 124, 12), type = h[156];
    if (fsize > size - off - 512) break;
    const meta = type === 0x4c || type === 0x4b || type === 0x78 || type === 0x67; // L K x g
    const reg = type === 0x30 || type === 0 || type === 0x37;
    let flags = 0;
    if (meta || (reg && fsize && WHOLE.has(headerName(h)))) flags |= 1;
    if (reg && fsize >= 8) { const m = await get(off + 512, 4); if (m[0] === 0 && m[1] === 0x61 && m[2] === 0x73 && m[3] === 0x6d) flags |= 2; }
    h[511] = flags;
    parts.push(h);
    if (flags & 1) { const d = new Uint8Array(pad(fsize)); d.set(await get(off + 512, fsize)); parts.push(d); }
    off += 512 + pad(fsize);
  }
  const index = new Uint8Array(parts.reduce((s, p) => s + p.length, 0) + 512); // ends with an empty header
  let o = 0;
  for (const p of parts) { index.set(p, o); o += p.length; }
  return index;
}

// The regular files an index names: [{ name, off, size, kind }], off = where the data is in the archive.
export function indexFiles(index) {
  const files = [];
  let real = 0, long = null;
  for (let off = 0; off + 512 <= index.length;) {
    const h = index.subarray(off, off + 512);
    if (!h[0]) break;
    const fsize = octal(h, 124, 12), type = h[156];
    const inl = type === 0x4c || type === 0x4b || type === 0x78 || type === 0x67 || (h[511] & 1);
    if (type === 0x4c) long = cstr(index, off + 512, fsize).replace(/^(\.\/)+/, '');
    else if (type === 0x30 || type === 0 || type === 0x37) {
      const name = long || headerName(h);
      long = null;
      files.push({ name, off: real + 512, size: fsize, whole: !!(h[511] & 1), wasm: !!(h[511] & 2),
        kind: (h[511] & 2) ? 'programs' : /\.(ttf|otf)$/i.test(name) ? 'fonts' : 'rest' });
    } else if (type !== 0x78 && type !== 0x67 && type !== 0x4b) long = null;
    real += 512 + pad(fsize);
    off += 512 + (inl ? pad(fsize) : 0);
  }
  return files;
}

// ---- third prototype (boot profiles, several ranges in one request, the index's tag) ----
// The tag of an index: tools/mkindex.mjs writes the archive's length and SHA-256 into the
// empty header that ends the index (after byte 0, which stays 0). { len, sha256 } or null.
export function indexTag(index) {
  if (!index || index.length < 512) return null;
  const m = /^ucos-image len=(\d+) sha256=([0-9a-f]{64})/.exec(cstr(index, index.length - 511, 200));
  return m ? { len: Number(m[1]), sha256: m[2] } : null;
}
// A boot profile is a text file beside the image, FILE.prof.NAME:
//   ucos-profile 1 NAME block=BYTES
//   b FIRST COUNT PATH   blocks FIRST..FIRST+COUNT-1 of PATH went into the kernel before the boot point
//   p PATH               the host compiled this program before the boot point
//   i PATH               a program started later in the recorded session (compiled in idle time, ucos.idle=MS)
// parseProfile gives byte ranges of the archive: { ranges: [{off,len}] merged and sorted, programs: [{off,len,name}], idle: [...] }.
// A path the image does not have is skipped (a profile of another image only costs).
export function parseProfile(text, files) {
  const byName = new Map(files.map((f) => [f.name, f]));
  const lines = text.split('\n');
  const head = /^ucos-profile 1 (\S+) block=(\d+)/.exec(lines[0] || '');
  if (!head) return null;
  const block = Number(head[2]), raw = [], programs = [], idle = [];
  let missing = 0;
  for (const line of lines.slice(1)) {
    const m = /^(b) (\d+) (\d+) (.+)$/.exec(line) || /^([pi]) (.+)$/.exec(line);
    if (!m) continue;
    const f = byName.get(m[m.length - 1]);
    if (!f || !f.size) { missing++; continue; }
    if (m[1] === 'b') {
      const lo = Math.min(Number(m[2]) * block, f.size), hi = Math.min((Number(m[2]) + Number(m[3])) * block, f.size);
      if (hi > lo) raw.push({ off: f.off + lo, len: hi - lo });
    } else (m[1] === 'p' ? programs : idle).push({ off: f.off, len: f.size, name: f.name });
  }
  raw.sort((a, b) => a.off - b.off);
  const ranges = [];
  for (const r of raw) {
    const last = ranges[ranges.length - 1];
    if (last && r.off <= last.off + last.len) last.len = Math.max(last.len, r.off + r.len - last.off);
    else ranges.push({ ...r });
  }
  return { name: head[1], block, ranges, programs, idle, missing };
}
// The text of a profile from a fetch log (boot/host.mjs, ucos.imagelog=1): entries
// { who: 'k' kernel | 'p' program, name, rel, len, at }, everything before `mark` (ms) is the boot.
export function makeProfile(name, block, entries, mark) {
  const blocks = new Map(), progs = [], idle = [];
  for (const e of entries) {
    if (e.who === 'p') { const list = e.at <= mark ? progs : idle; if (!progs.includes(e.name) && !idle.includes(e.name)) list.push(e.name); continue; }
    if (e.at > mark) continue;
    if (!blocks.has(e.name)) blocks.set(e.name, new Set());
    for (let b = Math.floor(e.rel / block); b * block < e.rel + e.len; b++) blocks.get(e.name).add(b);
  }
  const out = [`ucos-profile 1 ${name} block=${block}`];
  for (const [file, set] of blocks) {
    const list = [...set].sort((a, b) => a - b);
    for (let i = 0; i < list.length;) { let j = i; while (j + 1 < list.length && list[j + 1] === list[j] + 1) j++; out.push(`b ${list[i]} ${j - i + 1} ${file}`); i = j + 1; }
  }
  for (const p of progs) out.push('p ' + p);
  for (const p of idle) out.push('i ' + p);
  return out.join('\n') + '\n';
}
// One buffer that holds several ranges back to back -> a view per range.
const split = (buf, ranges) => { let o = 0; return ranges.map((r) => { const v = buf.subarray(o, o + r.len); o += r.len; return v; }); };
// A multipart/byteranges answer -> a view per range (the parts come in the order asked for).
function byteranges(buf, boundary, ranges) {
  const mark = new TextEncoder().encode('--' + boundary), dec1 = new TextDecoder('latin1');
  const find = (needle, from) => { outer: for (let i = from; i + needle.length <= buf.length; i++) { for (let k = 0; k < needle.length; k++) if (buf[i + k] !== needle[k]) continue outer; return i; } return -1; };
  const crlf2 = new Uint8Array([13, 10, 13, 10]);
  let p = 0, total = -1;
  const parts = ranges.map((r) => {
    const b = find(mark, p), h = b < 0 ? -1 : find(crlf2, b);
    const m = h < 0 ? null : /content-range:\s*bytes (\d+)-(\d+)\/(\d+)/i.exec(dec1.decode(buf.subarray(b, h)));
    if (!m || Number(m[1]) !== r.off || Number(m[2]) - Number(m[1]) + 1 !== r.len || h + 4 + r.len > buf.length) throw new Error('a multipart answer that does not match the ranges asked for');
    p = h + 4 + r.len; total = Number(m[3]);
    return buf.subarray(h + 4, p);
  });
  return { parts, total };
}

// Bytes already in memory (a test that read the archive itself): saves kernel memory, not the host's.
export async function memImage(tar) {
  const read = (off, len) => tar.subarray(off, off + len);
  return { size: tar.length, index: await makeIndex(read, tar.length), read: async (off, len) => read(off, len),
    readSync: (dst, at, off, len) => dst.set(tar.subarray(off, off + len), at),
    readMany: async (ranges) => ranges.map((r) => read(r.off, r.len)), profile: async () => null };
}
// Node: positional reads from the archive file. The index is kept beside it (FILE.idx) and
// made again when the archive is newer.
export async function fileImage(fs, path, { cache = true } = {}) {
  const fd = fs.openSync(path, 'r');
  const st = fs.fstatSync(fd);
  const readSync = (dst, at, off, len) => { for (let got = 0; got < len;) { const n = fs.readSync(fd, dst, at + got, len - got, off + got); if (n <= 0) throw new Error('short read of the image'); got += n; } };
  let index = null;
  const idx = path + '.idx';
  if (cache) try { if (fs.statSync(idx).mtimeMs >= st.mtimeMs) index = new Uint8Array(fs.readFileSync(idx)); } catch { /* not there */ }
  if (!index) {
    index = await makeIndex((off, len) => { const b = new Uint8Array(len); readSync(b, 0, off, len); return b; }, st.size);
    if (cache) try { fs.writeFileSync(idx, index); } catch { /* a read-only folder: build it each time */ }
  }
  const read = (off, len) => new Promise((resolve, reject) => {
    const b = new Uint8Array(len);
    let got = 0;
    const more = () => fs.read(fd, b, got, len - got, off + got, (err, n) => {
      if (err || n <= 0) return reject(err || new Error('short read of the image'));
      got += n;
      if (got < len) more(); else resolve(b);
    });
    if (len) more(); else resolve(b);
  });
  // Several ranges: answered together after one turn of the event loop, read one after the other from the
  // file (under Node this stands in for one request; 41 separate reads through the thread pool took 6 to 7 ms).
  const readMany = (ranges) => new Promise((resolve, reject) => setImmediate(() => {
    try { resolve(ranges.map((r) => { const b = new Uint8Array(r.len); readSync(b, 0, r.off, r.len); return b; })); } catch (e) { reject(e); }
  }));
  const profile = async (name) => { try { return fs.readFileSync(path + '.prof.' + name, 'utf8'); } catch { return null; } };
  return { size: st.size, index, read, readSync, readMany, profile };
}
// A Blob (the browser may keep it on disk; an array it cannot).
// profile(name): how the page gets a profile's text (a fetch beside the image), or nothing.
export async function blobImage(blob, index = null, profile = async () => null) {
  const read = async (off, len) => new Uint8Array(await blob.slice(off, off + len).arrayBuffer());
  // Several ranges: one Blob made of the slices, read with one call.
  const readMany = async (ranges) => split(new Uint8Array(await new Blob(ranges.map((r) => blob.slice(r.off, r.off + r.len))).arrayBuffer()), ranges);
  return { size: blob.size, index: index || await makeIndex(read, blob.size), read, readMany, profile };
}
// HTTP Range requests on the archive; the index comes from URL.idx (made at build time).
// A server that ignores Range answers 200 with everything: that is refused here.
// check: 'etag' (every answer's ETag must hold the first 32 digits of the SHA-256 in the index's
// tag, and its Content-Range the tag's length), 'length' (the length only), or nothing. An
// answer that fails the check is asked for once more past the browser's cache; then it is an error.
// cache: the fetch cache mode of the range requests (the page passes 'default' to let the HTTP cache keep them).
export async function rangeImage(url, fetchFn = fetch, { check = '', cache = undefined, stats = null } = {}) {
  const r = await fetchFn(url + '.idx', cache ? { cache: 'no-cache' } : undefined);
  if (!r.ok) throw new Error(`${url}.idx: HTTP ${r.status}`);
  const index = new Uint8Array(await r.arrayBuffer());
  const tag = indexTag(index);
  if (check && !tag) throw new Error(`${url}.idx carries no tag to check the archive against`);
  const st = stats || {};
  st.requests = 0; st.bytes = 0; st.checks = 0; st.mismatches = 0; st.checkMs = 0;
  const verify = (res, total) => {
    if (!check) return true;
    const t0 = performance.now();
    let ok = total === tag.len;
    if (ok && check === 'etag') ok = (res.headers.get('etag') || '').includes(tag.sha256.slice(0, 32));
    st.checks++; st.checkMs += performance.now() - t0;
    if (!ok) st.mismatches++;
    return ok;
  };
  const ask = async (value, ranges) => {
    for (let attempt = 0; ; attempt++) {
      const res = await fetchFn(url, { headers: { Range: value }, ...(attempt ? { cache: 'reload' } : cache ? { cache } : {}) });
      st.requests++;
      if (res.status !== 206) throw new Error(`${url}: HTTP ${res.status}, not a range`);
      const b = new Uint8Array(await res.arrayBuffer());
      st.bytes += b.length;
      const multi = /multipart\/byteranges;\s*boundary="?([^";]+)"?/i.exec(res.headers.get('content-type') || '');
      let parts, total;
      if (multi) ({ parts, total } = byteranges(b, multi[1], ranges));
      else {
        if (ranges.length !== 1) throw new Error(`${url}: several ranges asked for, one answer that is not multipart`);
        // A short body: seen from Chromium's HTTP cache when it held ranges of an older archive at these offsets.
        // With a check on, that is a failed check (asked for again past the cache); without, an error as before.
        if (b.length !== ranges[0].len && (!check || attempt)) throw new Error(`${url}: ${b.length} bytes for a range of ${ranges[0].len}`);
        parts = [b]; total = b.length !== ranges[0].len ? -1 : Number((/\/(\d+)\s*$/.exec(res.headers.get('content-range') || '') || [0, -1])[1]);
      }
      if (verify(res, total)) return parts;
      if (attempt) throw new Error(`${url}: the archive on the server is not the one the index describes`);
    }
  };
  const read = async (off, len) => (await ask(`bytes=${off}-${off + len - 1}`, [{ off, len }]))[0];
  // Several ranges: one request with a list of ranges; the server answers multipart/byteranges.
  const readMany = (ranges) => ask('bytes=' + ranges.map((x) => `${x.off}-${x.off + x.len - 1}`).join(','), ranges);
  const profile = async (name) => { const p = await fetchFn(`${url}.prof.${name}`).catch(() => null); return p && p.ok ? p.text() : null; };
  return { size: 0, index, read, readMany, profile, tag, stats: st };
}
// The whole archive from a source, for the old way of booting.
export async function wholeImage(img) { return img.read(0, img.size); }
