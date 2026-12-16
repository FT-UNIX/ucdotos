// SPDX-License-Identifier: GPL-2.0-or-later
// Prototype, measurements only: the boot image kept by the browser between visits, as a
// source for the lazy image (boot/image.mjs). Three places: the Cache API ('cache'), the
// origin private file system ('opfs'), IndexedDB in blocks of 64 KiB ('idb').
//
// A visit goes like this. The index (initrd.tar.idx) is asked for from the server, past the
// HTTP cache. It carries a tag: the length and SHA-256 of the archive it was made from
// (tools/mkindex.mjs). The store keeps the index it was filled for.
//   same tag as the stored one:  the stored bytes are used, nothing else is downloaded
//   another tag, or nothing stored: the archive is downloaded (initrd.tar.gz, unpacked as it
//                                arrives) and written; its length must be the tag's; then
//                                the new index is stored, last
//   the server does not answer:  the stored index and bytes are used (offline)
// st gets what happened: { visit: 'first' | 'later' | 'refill' | 'offline', idxMs, fillMs, openMs, bytes }.
import { blobImage, indexTag } from './image.mjs';

const BLOCK = 65536;
const idb = (req) => new Promise((ok, no) => { req.onsuccess = () => ok(req.result); req.onerror = () => no(req.error); });
const done = (tx) => new Promise((ok, no) => { tx.oncomplete = () => ok(); tx.onerror = tx.onabort = () => no(tx.error); });

async function cacheStore() {
  const c = await caches.open('ucos-image');
  return {
    async index() { const r = await c.match('/ucos-image/idx'); return r ? new Uint8Array(await r.arrayBuffer()) : null; },
    async fill(stream) { await c.delete('/ucos-image/idx'); await c.put('/ucos-image/tar', new Response(stream, { headers: { 'content-type': 'application/x-tar' } })); },
    async keep(index) { await c.put('/ucos-image/idx', new Response(index)); },
    async open(index, profile) { const r = await c.match('/ucos-image/tar'); if (!r) throw new Error('the stored image is gone'); return blobImage(await r.blob(), index, profile); },
  };
}
async function opfsStore() {
  const dir = await navigator.storage.getDirectory();
  return {
    async index() { try { return new Uint8Array(await (await (await dir.getFileHandle('initrd.tar.idx')).getFile()).arrayBuffer()); } catch { return null; } },
    async fill(stream) {
      try { await dir.removeEntry('initrd.tar.idx'); } catch { /* none */ }
      const w = await (await dir.getFileHandle('initrd.tar', { create: true })).createWritable(); // main thread; a sync access handle would need a Worker
      await stream.pipeTo(w);
    },
    async keep(index) { const w = await (await dir.getFileHandle('initrd.tar.idx', { create: true })).createWritable(); await w.write(index); await w.close(); },
    async open(index, profile) { return blobImage(await (await dir.getFileHandle('initrd.tar')).getFile(), index, profile); },
  };
}
async function idbStore() {
  const open = indexedDB.open('ucos-image', 1);
  open.onupgradeneeded = () => { open.result.createObjectStore('blocks'); open.result.createObjectStore('meta'); };
  const db = await idb(open);
  const blocks = (tx, lo, hi) => idb(tx.objectStore('blocks').getAll(IDBKeyRange.bound(lo, hi)));
  const cut = (parts, off, len) => { // parts: the blocks from floor(off / BLOCK) on
    const out = new Uint8Array(len);
    let at = off % BLOCK, o = 0;
    for (const b of parts) { const n = Math.min(b.length - at, len - o); out.set(b.subarray(at, at + n), o); o += n; at = 0; if (o === len) break; }
    if (o !== len) throw new Error('blocks of the stored image are missing');
    return out;
  };
  return {
    async index() { return (await idb(db.transaction('meta').objectStore('meta').get('idx'))) || null; },
    async fill(stream) {
      let tx = db.transaction(['blocks', 'meta'], 'readwrite');
      tx.objectStore('meta').delete('idx'); tx.objectStore('blocks').clear();
      await done(tx);
      const reader = stream.getReader();
      let cur = new Uint8Array(BLOCK), fill = 0, n = 0, batch = [];
      const flush = async () => { tx = db.transaction('blocks', 'readwrite'); for (const [k, v] of batch) tx.objectStore('blocks').put(v, k); batch = []; await done(tx); };
      for (;;) {
        const { done: end, value } = await reader.read();
        if (end) break;
        for (let o = 0; o < value.length;) {
          const take = Math.min(BLOCK - fill, value.length - o);
          cur.set(value.subarray(o, o + take), fill); fill += take; o += take;
          if (fill === BLOCK) { batch.push([n++, cur]); cur = new Uint8Array(BLOCK); fill = 0; if (batch.length === 32) await flush(); }
        }
      }
      if (fill) batch.push([n++, cur.slice(0, fill)]);
      if (batch.length) await flush();
    },
    async keep(index) { const tx = db.transaction('meta', 'readwrite'); tx.objectStore('meta').put(index, 'idx'); await done(tx); },
    async open(index, profile) {
      const read = async (off, len) => cut(await blocks(db.transaction('blocks'), Math.floor(off / BLOCK), Math.floor((off + len - 1) / BLOCK)), off, len);
      // Several ranges: one transaction, one getAll per range.
      const readMany = async (ranges) => { const tx = db.transaction('blocks'); return (await Promise.all(ranges.map((r) => blocks(tx, Math.floor(r.off / BLOCK), Math.floor((r.off + r.len - 1) / BLOCK))))).map((parts, i) => cut(parts, ranges[i].off, ranges[i].len)); };
      return { size: indexTag(index).len, index, read, readMany, profile };
    },
  };
}

export async function storedImage(kind, base, { st = {}, profile = async () => null, say = () => {} } = {}) {
  const store = await (kind === 'cache' ? cacheStore() : kind === 'opfs' ? opfsStore() : idbStore());
  let t0 = performance.now();
  const [fresh, stored] = await Promise.all([
    fetch(`${base}/initrd.tar.idx`, { cache: 'no-cache' }).then(async (r) => r.ok ? new Uint8Array(await r.arrayBuffer()) : null, () => null),
    store.index().catch(() => null)]);
  st.idxMs = performance.now() - t0;
  const ft = fresh && indexTag(fresh), stt = stored && indexTag(stored);
  let index = stored;
  if (!fresh && !stored) throw new Error('no image: the server does not answer and nothing is stored');
  if (fresh && !ft) throw new Error('initrd.tar.idx carries no tag');
  if (!fresh) st.visit = 'offline';
  else if (stt && stt.sha256 === ft.sha256) st.visit = 'later';
  else {
    st.visit = stored ? 'refill' : 'first';
    t0 = performance.now();
    let r = await fetch(`${base}/initrd.tar.gz`);
    let body;
    if (r.ok) body = r.body.pipeThrough(new DecompressionStream('gzip'));
    else { r = await fetch(`${base}/initrd.tar`); if (!r.ok) throw new Error(`${base}/initrd.tar: HTTP ${r.status}`); body = r.body; }
    let bytes = 0;
    await store.fill(body.pipeThrough(new TransformStream({ transform(chunk, c) { bytes += chunk.length; c.enqueue(chunk); } })));
    if (bytes !== ft.len) throw new Error(`the archive is ${bytes} bytes, the index describes one of ${ft.len}`);
    await store.keep(fresh); // last: a fill that was cut short is not trusted on the next visit
    st.fillMs = performance.now() - t0; st.bytes = bytes;
    index = fresh;
  }
  t0 = performance.now();
  const img = await store.open(index, profile);
  st.openMs = performance.now() - t0;
  say(`  image: ${kind}, ${st.visit} visit\n`);
  return img;
}
