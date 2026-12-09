// Reads one file out of a ZIP archive held in memory (the release archives: nfscarbon.nro and nfscarbon.toml,
// stored or deflated). Deflate is undone by the browser's own DecompressionStream, and every file is checked
// against the CRC-32 its archive records.

import { crc32Update } from './zip.js';

function le16(data, offset) {
  return data[offset] | (data[offset + 1] << 8);
}

function le32(data, offset) {
  return (data[offset] | (data[offset + 1] << 8) | (data[offset + 2] << 16) | (data[offset + 3] << 24)) >>> 0;
}

// The central directory: [{ name, method, crc, compressedSize, size, localOffset }].
export function listZip(data) {
  let end = -1;
  for (let i = data.length - 22; i >= Math.max(0, data.length - 22 - 65535); i--) {
    if (le32(data, i) === 0x06054b50) {
      end = i;
      break;
    }
  }
  if (end < 0) {
    throw new Error('not a ZIP archive');
  }
  const count = le16(data, end + 10);
  let at = le32(data, end + 16);
  const entries = [];
  const decoder = new TextDecoder();
  for (let i = 0; i < count; i++) {
    if (at + 46 > data.length || le32(data, at) !== 0x02014b50) {
      throw new Error('damaged ZIP directory');
    }
    const nameLength = le16(data, at + 28);
    const extraLength = le16(data, at + 30);
    const commentLength = le16(data, at + 32);
    entries.push({
      name: decoder.decode(data.subarray(at + 46, at + 46 + nameLength)),
      method: le16(data, at + 10),
      crc: le32(data, at + 16),
      compressedSize: le32(data, at + 20),
      size: le32(data, at + 24),
      localOffset: le32(data, at + 42),
    });
    at += 46 + nameLength + extraLength + commentLength;
  }
  return entries;
}

async function inflateRaw(bytes) {
  const stream = new Blob([bytes]).stream().pipeThrough(new DecompressionStream('deflate-raw'));
  return new Uint8Array(await new Response(stream).arrayBuffer());
}

// The contents of `name` (the last part of the path is enough: "nfscarbon.nro").
export async function extractFromZip(data, name) {
  const wanted = name.toLowerCase();
  const entry = listZip(data).find((e) => e.name.toLowerCase() === wanted ||
    e.name.toLowerCase().endsWith(`/${wanted}`));
  if (!entry) {
    throw new Error(`${name} is not in the archive`);
  }
  const at = entry.localOffset;
  if (at + 30 > data.length || le32(data, at) !== 0x04034b50) {
    throw new Error(`damaged ZIP entry: ${entry.name}`);
  }
  const start = at + 30 + le16(data, at + 26) + le16(data, at + 28);
  const packed = data.subarray(start, start + entry.compressedSize);
  let bytes;
  if (entry.method === 0) {
    bytes = packed.slice();
  } else if (entry.method === 8) {
    bytes = await inflateRaw(packed);
  } else {
    throw new Error(`${entry.name}: unsupported compression ${entry.method}`);
  }
  if (bytes.length !== entry.size || crc32Update(0, bytes) !== entry.crc) {
    throw new Error(`${entry.name}: damaged (size or CRC-32 does not match)`);
  }
  return bytes;
}
