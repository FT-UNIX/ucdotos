#!/usr/bin/env node
// SPDX-License-Identifier: GPL-2.0-or-later
// Makes the zone table the C library reads for TZ=NAME when there is no zone file
// (libc/src/tz.c, docs/syscalls/time.md section 5.4): one line per zone, its name and the
// POSIX TZ string at the end of its compiled zone file, which is the zone's rule today.
//   node tools/zonetab.mjs [/usr/share/zoneinfo] > rootfs/usr/share/zoneinfo/tzrules.tab
// The data is IANA's time zone database (public domain), as compiled on the machine that
// runs this; its version goes into the first line.
import fs from 'node:fs';
import path from 'node:path';

const root = process.argv[2] || '/usr/share/zoneinfo';
const skip = new Set(['posix', 'right', 'posixrules', 'localtime']); // copies and the default-rules file
const zones = [];
(function walk(dir, rel) {
  for (const e of fs.readdirSync(dir, { withFileTypes: true }).sort((a, b) => (a.name < b.name ? -1 : 1))) {
    const name = rel ? `${rel}/${e.name}` : e.name;
    if (!rel && skip.has(e.name)) continue;
    const full = path.join(dir, e.name);
    if (e.isDirectory()) { walk(full, name); continue; }
    const rule = footer(fs.readFileSync(full));
    if (rule) zones.push([name, rule]);
  }
})(root, '');

// The footer of a TZif file of version 2 or later (RFC 8536 section 3.3): after the
// 32-bit block and the 64-bit block, a POSIX TZ string between two newlines.
function footer(b) {
  if (b.length < 44 || b.toString('latin1', 0, 4) !== 'TZif' || b[4] < 0x32) return null;
  const counts = (o) => [0, 1, 2, 3, 4, 5].map((i) => b.readUInt32BE(o + 20 + 4 * i));
  const size = (c, t) => c[3] * t + c[3] + c[4] * 6 + c[5] + c[2] * (t + 4) + c[1] + c[0];
  let o = 44 + size(counts(0), 4);
  if (o + 44 > b.length || b.toString('latin1', o, o + 4) !== 'TZif') return null;
  o += 44 + size(counts(o), 8);
  if (b[o] !== 0x0a) return null;
  const end = b.indexOf(0x0a, o + 1);
  const s = end > o ? b.toString('latin1', o + 1, end) : '';
  return s && !/\s/.test(s) ? s : null;
}

let version = 'unknown';
try { version = /^# version (\S+)/m.exec(fs.readFileSync(path.join(root, 'tzdata.zi'), 'latin1'))[1]; } catch { /* no tzdata.zi */ }
const out = [`# IANA time zone database ${version} (public domain): the rule each zone follows today, as a`,
  '# POSIX TZ string. Made by tools/zonetab.mjs from the compiled zone files. Read by libc/src/tz.c.'];
for (const [n, r] of zones) out.push(`${n} ${r}`);
process.stdout.write(out.join('\n') + '\n');
