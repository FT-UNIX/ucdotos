// SPDX-License-Identifier: GPL-2.0-or-later
// The host half of /dev/dsp (kernel/audio.c). The kernel hands over each stream's
// 16-bit stereo samples; this file only moves them:
//   in a browser, to the mixer on the audio thread (boot/audio-worklet.js), one message per
//   write, with the buffer transferred, not copied again;
//   under Node (tests) or a browser without Web Audio, to a stand-in that "plays" in real
//   time, so writers are paced as on a real device, and that can save the mixed output
//   to a file (raw 16-bit stereo) for tests to check.
// Either way the kernel hears back how many frames of each stream have played
// (audio_played) and when a stream ran dry while it was being fed (audio_underrun).
const isNode = typeof process !== 'undefined' && !!(process.versions && process.versions.node);
const fs = isNode ? await import('node:fs') : null;

export function audio(getK, opts = {}) {
  if (opts.lazy) return lazy(getK, opts);
  const ctx = opts.context || null;
  const rate = ctx ? ctx.sampleRate : 48000;
  return ctx ? worklet(getK, ctx, opts) : standIn(getK, rate, opts);
}

// PROTOTYPE (memory study, lead A). The AudioContext is made on first use, not at boot:
//   opts.lazy = 'open'   at the first open of /dev/dsp (the rate a program then asks for is the device's own)
//   opts.lazy = 'write'  at the first write. The rate is promised before the context exists, so
//                        it is fixed at 48000 and the context is made at that rate (the browser
//                        resamples if the device runs at another).
//   opts.makeContext(rate)  returns a new AudioContext (rate 0: the device's own), or null
//   opts.idleClose = seconds with no stream open after which the context is closed (0: never)
// Until the context exists, opens, volumes and resets are remembered and replayed.
function lazy(getK, opts) {
  let dev = null, ctx = null, idleTimer = 0;
  const open = new Map();   // id -> [l, r] or null: the streams open now
  const stats = { lazy: opts.lazy, made: 0, closed: 0, writeAt: 0, firsts: [] };
  if (opts.expose) opts.expose(stats);
  const need = () => {
    if (dev) return dev;
    const t0 = performance.now();
    ctx = opts.makeContext(opts.lazy === 'write' ? 48000 : 0);
    stats.made++;
    stats.ctxMs = performance.now() - t0;
    const o = { ...opts, expose: (s) => { stats.dev = s; if (s.first) stats.firsts.push(s.first); } };
    dev = ctx ? worklet(getK, ctx, o) : standIn(getK, 48000, o);
    for (const [id, v] of open) { dev.audio_open(id); if (v) dev.audio_volume(id, v[0], v[1]); }
    return dev;
  };
  const idle = () => {
    clearTimeout(idleTimer);
    if (!opts.idleClose || open.size || !dev) return;
    idleTimer = setTimeout(() => {
      if (open.size || !dev) return;
      const c = ctx;
      dev = null; ctx = null;
      stats.closed++;
      stats.closeAt = Date.now();
      if (c) c.close().then(() => { stats.closeDoneAt = Date.now(); if (opts.onContext) opts.onContext(null); });
    }, opts.idleClose * 1000);
  };
  return {
    audio_rate: () => (opts.lazy === 'write' ? (dev ? dev.audio_rate() : 48000) : need().audio_rate()),
    audio_open: (id) => { clearTimeout(idleTimer); open.set(id, null); if (opts.lazy === 'open') need(); if (dev) dev.audio_open(id); },
    audio_write: (id, ptr, len) => { if (!dev) stats.writeAt = Date.now(); need().audio_write(id, ptr, len); },
    audio_close: (id) => { open.delete(id); if (dev) dev.audio_close(id); idle(); },
    audio_volume: (id, l, r) => { if (open.has(id)) open.set(id, [l, r]); if (dev) dev.audio_volume(id, l, r); },
    audio_reset: (id) => { if (dev) dev.audio_reset(id); },
  };
}

function worklet(getK, ctx, opts) {
  let node = null, fallback = null;
  const pending = [];          // messages sent before the worklet module has loaded
  // What the page can show when sound does not work: window.ucosAudio in the console.
  // played stays 0 while the context is suspended (no click or key press yet) or the
  // mixer did not load.
  const stats = { rate: ctx.sampleRate, context: ctx.state, mixer: 'loading', writes: 0, played: 0, underruns: 0 };
  // PROTOTYPE: times of the first sound (Date.now(), the one clock the audio thread shares)
  const first = stats.first = { ctxAt: Date.now(), writeAt: 0, mixerAt: 0, heardAt: 0, heardSeenAt: 0, playedAt: 0, stateAtWrite: '' };
  ctx.addEventListener('statechange', () => { stats.context = ctx.state; });
  if (opts.expose) opts.expose(stats);
  const say = (m) => { console.warn('[audio] ' + m); if (opts.log) opts.log(`[audio] ${m}\n`); };
  const send = (m, transfer) => { if (node) node.port.postMessage(m, transfer || []); else if (!fallback) pending.push([m, transfer]); };
  // Browsers give AudioWorklet only on https and on localhost. Anywhere else the page must
  // still boot: without it the mixer cannot load, and sound falls back to silence (below).
  const load = ctx.audioWorklet
    ? ctx.audioWorklet.addModule(new URL('./audio-worklet.js', import.meta.url))
    : Promise.reject(new Error('no AudioWorklet here: the page is not on https or localhost'));
  load.then(() => {
    node = new AudioWorkletNode(ctx, 'ucos-mixer', { numberOfInputs: 0, numberOfOutputs: 1, outputChannelCount: [2] });
    node.connect(ctx.destination);
    node.port.onmessage = (e) => {
      if (e.data.first) { if (!first.heardAt) { first.heardAt = e.data.first; first.heardSeenAt = Date.now(); } return; }
      if (!first.playedAt && e.data.played.length) first.playedAt = Date.now();
      const k = getK();
      for (const [id, frames] of e.data.played) { k.audio_played(id, frames); stats.played += frames; }
      for (const id of e.data.under) { k.audio_underrun(id); stats.underruns++; }
    };
    node.onprocessorerror = (e) => { stats.mixer = 'crashed'; say('the mixer stopped: ' + (e.message || 'processor error')); };
    for (const [m, t] of pending) node.port.postMessage(m, t || []);
    pending.length = 0;
    stats.mixer = 'ready';
    first.mixerAt = Date.now();
  }).catch((e) => {
    // No mixer: play silently in real time instead, so programs that wait for their sound
    // to play (audiod, play) do not wait forever.
    stats.mixer = 'failed: ' + e.message;
    say('no sound, the mixer did not load: ' + e.message);
    fallback = standIn(getK, ctx.sampleRate, {});
    for (const [m] of pending) if (m.t === 'open') fallback.audio_open(m.id);
    pending.length = 0;
  });
  // A fallback stand-in takes over calls only after the mixer failed.
  const via = (name, f) => (...a) => (fallback ? fallback[name](...a) : f(...a));
  return {
    audio_rate: () => ctx.sampleRate,
    audio_open: via('audio_open', (id) => send({ t: 'open', id })),
    audio_write: via('audio_write', (id, ptr, len) => {
      stats.writes++;
      if (!first.writeAt) { first.writeAt = Date.now(); first.stateAtWrite = ctx.state; }
      const d = new Int16Array(getK().memory.buffer.slice(ptr, ptr + len)); // the one copy out of kernel memory
      send({ t: 'w', id, d }, [d.buffer]);
    }),
    audio_close: via('audio_close', (id) => send({ t: 'close', id })),
    audio_volume: via('audio_volume', (id, l, r) => send({ t: 'vol', id, l, r })),
    audio_reset: via('audio_reset', (id) => send({ t: 'reset', id })),
  };
}

// A device that plays in real time without a sound card. Mixed output, if asked for,
// goes to opts.capture (a file path): 16-bit stereo, integer arithmetic, so a test can
// compare it exactly.
function standIn(getK, rate, opts) {
  const streams = new Map();   // id -> { q: [Int16Array], off, l, r, fed, dry, dryAt, closing }
  const out = opts.capture && fs ? fs.openSync(opts.capture, 'w') : null;
  let timer = null, last = 0, owed = 0;
  const stats = { rate, underruns: 0, writes: 0 };
  if (opts.expose) opts.expose(stats);
  const fresh = () => ({ q: [], off: 0, l: 100, r: 100, fed: false, dry: false, dryAt: 0, closing: false });
  function tick() {
    const now = performance.now();
    owed += (now - last) * rate / 1000;
    last = now;
    const n = Math.floor(owed);
    owed -= n;
    if (!n) return;
    const mix = out ? new Int32Array(2 * n) : null;
    const k = getK();
    for (const [id, s] of streams) {
      let i = 0;
      while (i < n && s.q.length) {
        const c = s.q[0], take = Math.min((c.length - s.off) >> 1, n - i);
        if (mix) for (let j = 0, o = s.off; j < take; j++, o += 2) { mix[2 * (i + j)] += c[o] * s.l / 100 | 0; mix[2 * (i + j) + 1] += c[o + 1] * s.r / 100 | 0; }
        i += take;
        s.off += take * 2;
        if (s.off >= c.length) { s.q.shift(); s.off = 0; }
      }
      if (i) k.audio_played(id, i);
      if (!s.q.length) {
        if (s.closing) { streams.delete(id); continue; }
        if (s.fed && !s.dry && i < n) { s.dry = true; s.dryAt = now; }
      }
    }
    if (mix) {
      const b = new Int16Array(2 * n);
      for (let i = 0; i < b.length; i++) b[i] = mix[i] > 32767 ? 32767 : mix[i] < -32768 ? -32768 : mix[i];
      fs.writeSync(out, b);
    }
    let busy = false;
    for (const s of streams.values()) if (s.q.length) busy = true;
    if (!busy) { clearInterval(timer); timer = null; }   // nothing queued: no timer, no cost
  }
  function wake() { if (!timer) { last = performance.now(); owed = 0; timer = setInterval(tick, 10); } }
  return {
    audio_rate: () => rate,
    audio_open: (id) => streams.set(id, fresh()),
    audio_write(id, ptr, len) {
      stats.writes++;
      let s = streams.get(id);
      if (!s) { s = fresh(); streams.set(id, s); }
      const now = performance.now();
      if (s.dry && now - s.dryAt < 500) { getK().audio_underrun(id); stats.underruns++; }
      s.dry = false;
      s.fed = true;
      s.q.push(new Int16Array(getK().memory.buffer.slice(ptr, ptr + len)));
      wake();
    },
    audio_close: (id) => { const s = streams.get(id); if (s) s.closing = true; },
    audio_volume: (id, l, r) => { const s = streams.get(id); if (s) { s.l = l; s.r = r; } },
    audio_reset: (id) => { const s = streams.get(id); if (s) { s.q = []; s.off = 0; s.dry = false; } },
  };
}
