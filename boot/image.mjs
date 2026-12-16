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

// Bytes already in memory (a test that read the archive itself): saves kernel memory, not the host's.
export async function memImage(tar) {
  const read = (off, len) => tar.subarray(off, off + len);
  return { size: tar.length, index: await makeIndex(read, tar.length), read: async (off, len) => read(off, len),
    readSync: (dst, at, off, len) => dst.set(tar.subarray(off, off + len), at) };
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
  return { size: st.size, index, read, readSync };
}
// A Blob (the browser may keep it on disk; an array it cannot).
export async function blobImage(blob, index = null) {
  const read = async (off, len) => new Uint8Array(await blob.slice(off, off + len).arrayBuffer());
  return { size: blob.size, index: index || await makeIndex(read, blob.size), read };
}
// HTTP Range requests on the archive; the index comes from URL.idx (made at build time).
// A server that ignores Range answers 200 with everything: that is refused here.
export async function rangeImage(url, fetchFn = fetch) {
  const r = await fetchFn(url + '.idx');
  if (!r.ok) throw new Error(`${url}.idx: HTTP ${r.status}`);
  const index = new Uint8Array(await r.arrayBuffer());
  const read = async (off, len) => {
    const res = await fetchFn(url, { headers: { Range: `bytes=${off}-${off + len - 1}` } });
    if (res.status !== 206) throw new Error(`${url}: HTTP ${res.status}, not a range`);
    const b = new Uint8Array(await res.arrayBuffer());
    if (b.length !== len) throw new Error(`${url}: ${b.length} bytes for a range of ${len}`);
    return b;
  };
  return { size: 0, index, read };
}
// The whole archive from a source, for the old way of booting.
export async function wholeImage(img) { return img.read(0, img.size); }
