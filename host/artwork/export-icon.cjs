// Optional maintainer tool, run with Node.js and sharp when replacing the master PNG.
// The Windows build uses the committed exports and has no Node.js dependency.
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const sharp = require('sharp');
const source = path.join(__dirname, 'RobotHost.png');
const sizes = [16, 20, 24, 30, 32, 36, 40, 48, 60, 64, 72, 80, 96, 128, 256];

// Small Windows icons use a bottom-up BGRA bitmap and a DWORD-aligned AND mask.
function dib(rgba, size) {
  const stride = Math.ceil(size / 32) * 4;
  const bits = size * size * 4;
  const data = Buffer.alloc(40 + bits + stride * size);
  data.writeUInt32LE(40);
  data.writeInt32LE(size, 4);
  data.writeInt32LE(size * 2, 8);
  data.writeUInt16LE(1, 12);
  data.writeUInt16LE(32, 14);
  data.writeUInt32LE(bits, 20);
  for (let y = 0; y < size; ++y) {
    for (let x = 0; x < size; ++x) {
      const src = ((size - 1 - y) * size + x) * 4;
      const dst = 40 + (y * size + x) * 4;
      data[dst] = rgba[src + 2];
      data[dst + 1] = rgba[src + 1];
      data[dst + 2] = rgba[src];
      data[dst + 3] = rgba[src + 3];
      if (!rgba[src + 3]) data[40 + bits + y * stride + (x >> 3)] |= 128 >> (x % 8);
    }
  }
  return data;
}

async function write() {
  const input = sharp(source);
  const meta = await input.metadata();
  if (!meta.hasAlpha || meta.width !== meta.height || meta.width < 256)
    throw Error('Expected a square RGBA master of at least 256 pixels');
  const header = Buffer.alloc(6 + 16 * sizes.length);
  header.writeUInt16LE(1, 2);
  header.writeUInt16LE(sizes.length, 4);
  const layers = [];
  let offset = header.length;
  for (const [i, size] of sizes.entries()) {
    const image = input.clone().resize(size, size, {kernel: 'lanczos3', fastShrinkOnLoad: false});
    const bytes = size <= 48
      ? dib(await image.raw().toBuffer(), size)
      : await image.png({compressionLevel: 9}).toBuffer();
    if (size === 96) fs.writeFileSync(path.join(__dirname, '../src/web/robot-mark.png'), bytes);
    const at = 6 + i * 16;
    header[at] = header[at + 1] = size % 256;
    header.writeUInt16LE(1, at + 4);
    header.writeUInt16LE(32, at + 6);
    header.writeUInt32LE(bytes.length, at + 8);
    header.writeUInt32LE(offset, at + 12);
    layers.push(bytes);
    offset += bytes.length;
  }
  fs.writeFileSync(path.join(__dirname, '../src/app/RobotHost.ico'), Buffer.concat([header, ...layers]));
}
write().catch(err => { console.error(err); process.exitCode = 1; });
