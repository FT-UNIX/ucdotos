// SPDX-License-Identifier: GPL-2.0-or-later
// Write the index of a boot image beside it (FILE.idx), for the lazy image (boot/image.mjs).
//   node tools/mkindex.mjs build-NAME/initrd.tar [more.tar ...]
// The index ends with an empty header. Its bytes after the first carry a tag,
// "ucos-image len=BYTES sha256=HEX": the archive this index was made from. A source can hold
// the answers of a server against it (boot/image.mjs, rangeImage and the stored sources).
import fs from 'node:fs';
import crypto from 'node:crypto';
import { fileImage, indexFiles, indexTag } from '../boot/image.mjs';
for (const path of process.argv.slice(2)) {
  try { fs.unlinkSync(path + '.idx'); } catch { /* none yet */ }
  const img = await fileImage(fs, path);
  const t0 = performance.now();
  const sha = crypto.createHash('sha256').update(fs.readFileSync(path)).digest('hex');
  const ms = performance.now() - t0;
  img.index.set(new TextEncoder().encode(`ucos-image len=${img.size} sha256=${sha}`), img.index.length - 511);
  fs.writeFileSync(path + '.idx', img.index);
  const files = indexFiles(img.index);
  console.log(`${path}.idx: ${img.index.length} bytes for ${files.length} regular files, ${files.reduce((s, f) => s + f.size, 0)} bytes of file data, ${files.filter((f) => f.whole).length} kept whole; tag ${JSON.stringify(indexTag(img.index))} (hash took ${ms.toFixed(1)} ms)`);
}
