// SPDX-License-Identifier: GPL-2.0-or-later
// Write the index of a boot image beside it (FILE.idx), for the lazy image (boot/image.mjs).
//   node tools/mkindex.mjs build-NAME/initrd.tar [more.tar ...]
import fs from 'node:fs';
import { fileImage, indexFiles } from '../boot/image.mjs';
for (const path of process.argv.slice(2)) {
  try { fs.unlinkSync(path + '.idx'); } catch { /* none yet */ }
  const img = await fileImage(fs, path);
  const files = indexFiles(img.index);
  console.log(`${path}.idx: ${img.index.length} bytes for ${files.length} regular files, ${files.reduce((s, f) => s + f.size, 0)} bytes of file data, ${files.filter((f) => f.whole).length} kept whole`);
}
