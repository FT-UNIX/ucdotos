// Runs in the page before its own script (tools/browser.mjs --preload). With ?bench=shell|term|desktop
// it times one boot from inside the page through the hooks of boot/page.mjs and leaves the result in
// window.ucosBench; window.ucosBench.promise resolves when it is done.
(() => {
  const kind = new URLSearchParams(location.search).get('bench');
  if (!kind) return;
  let buf = '';
  const waiters = [];
  const waitFor = (text) => new Promise((ok) => { if (buf.includes(text)) ok(); else waiters.push({ text, ok }); });
  const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
  let finish;
  const B = window.ucosBench = { kind, done: false, promise: new Promise((r) => { finish = r; }) };
  window.ucosHook = {
    log(text) {
      buf += text;
      if (kind === 'term' && !B.termFirst) { const m = /\[term-first\][^\n]*\n/.exec(buf); if (m) { B.termFirstAt = performance.now(); B.termFirst = m[0].trim(); } }
      for (let i = waiters.length - 1; i >= 0; i--) if (buf.includes(waiters[i].text)) waiters.splice(i, 1)[0].ok();
    },
    boot(sys, marks) { B.bootAt = performance.now(); run(sys, marks).catch((e) => { B.error = String(e && e.stack || e); }).then(() => { B.marks = { ...marks }; B.tail = buf.slice(-300); B.done = true; finish(1); }); },
  };
  async function run(sys, marks) {
    if (kind === 'shell') {
      sys.consoleInput('echo UP_$((1+1))\n');
      await waitFor('UP_2');
      B.tShell = performance.now();
      await sleep(800); // room for the idle compile (ucos.idle=300), the same wait in every mode
      let n = 0;
      const cmd = async (text) => {
        const mark = 'MARK_' + (++n) + '_';
        const t = performance.now();
        sys.consoleInput(`${text}; echo ${mark}$((${n}+1000))\n`);
        await waitFor(mark + (n + 1000));
        return performance.now() - t;
      };
      B.sort = []; B.small = []; B.font = [];
      for (let k = 0; k < 4; k++) B.sort.push(await cmd('sort /etc/passwd >/dev/null'));
      for (let k = 0; k < 3; k++) B.small.push(await cmd('cat /etc/hostname >/dev/null'));
      for (let k = 0; k < 4; k++) B.font.push(await cmd('cat /usr/share/fonts/JetBrainsMonoNerdFontMono-Regular.ttf >/dev/null'));
    } else if (kind === 'term') {
      await waitFor('[term-first]');
      await sleep(1200);
    } else {
      for (let i = 0; i < 400 && !marks.firstFrame; i++) await sleep(25);
      await sleep(1500);
    }
  }
})();
