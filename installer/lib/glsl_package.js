// deko3d_glsl.bin: the game's shaders as the program reads them (app/renut/renut_engine/gpu/banjo_renut_deko3d.cpp,
// OpenInstalled; tools/deko3d_shader_package.py writes the same on the PC, compressed). From nfsmw-nx-installer's
// lib/glsl_package.js (StevensND, after ChanseyIsTheBest's renut_nx_ultimate_installer), GPL-3.0; nfscarbon-nx: its own tag, and a
// dictionary, with which the program keeps the whole file in memory instead of reading each shader from the card.
//
//   header (32 bytes): "BDKG", 2, count, dictionary size, table offset, data offset, info offset, info size
//   dictionary
//   table: per shader (56 bytes, sorted by hash): u64 hash, u32 offset (from the data), compressed size, size, stage
//          (0 vertex, 4 pixel), 8 x u32 bool constant mask (ids 1000-1255 the GLSL defines)
//   info:  tag (16 bytes), u32 vertex input count, u32 literal count, then per table entry 24 x u32: specConstantsMask,
//          vertexFetchMemoryMask, textureFetchMask, memExportConstants[8], floatConstants[8], vertexInputOffset,
//          vertexInputCount, literalOffset, literalCount, shaderFlags; then the vertex inputs (8 bytes: usage, usageIndex,
//          fetchIndex, format, flags, strideDwords, u16 offsetDwords), then the literals (u32 register, 4 x u32 value)
//   data:  the shaders' GLSL, each one zstd frame, 8-byte aligned

// The translator and GLSL chain the program expects: kInstalledTag there, TAG in tools/deko3d_shader_package.py.
export const PACKAGE_TAG = 'nfscarbon-glsl1';

// The frames hold their text as it is, so nothing is taken from this; its being there is what counts (see above).
const DICTIONARY = 'nfscarbon-nx: these frames are not compressed, and need no dictionary.';

const ZSTD_MAGIC = 0xfd2fb528;
const MAX_RAW_BLOCK = 128 * 1024;

const aligned = (n) => n + ((8 - (n % 8)) % 8);

// One zstd frame holding `bytes` in raw blocks: single segment, 4-byte content size, no checksum, no dictionary id.
export function zstdRawFrame(bytes) {
  const blocks = Math.max(1, Math.ceil(bytes.length / MAX_RAW_BLOCK));
  const out = new Uint8Array(9 + blocks * 3 + bytes.length);
  const view = new DataView(out.buffer);
  view.setUint32(0, ZSTD_MAGIC, true);
  out[4] = (2 << 6) | (1 << 5);
  view.setUint32(5, bytes.length, true);
  let at = 9;
  for (let b = 0; b < blocks; b++) {
    const chunk = bytes.subarray(b * MAX_RAW_BLOCK, (b + 1) * MAX_RAW_BLOCK);
    const header = (b === blocks - 1 ? 1 : 0) | (chunk.length << 3);
    out.set([header & 0xff, (header >>> 8) & 0xff, (header >>> 16) & 0xff], at);
    out.set(chunk, at + 3);
    at += 3 + chunk.length;
  }
  return out;
}

function boolMask(text) {
  const mask = new Uint32Array(8);
  for (const m of text.matchAll(/#define SPIRV_CROSS_CONSTANT_ID_(\d+) /g)) {
    const i = Number(m[1]);
    if (i >= 1000 && i < 1256) {
      mask[(i - 1000) >> 5] |= 1 << ((i - 1000) & 31);
    }
  }
  return mask;
}

// The translator's text (wasm/src/game_shaders.cpp, gs_numbers): the shader's line of the program's table.
export function parseNumbers(text) {
  const n = { vertexInputs: [], literals: [] };
  for (const line of text.split('\n')) {
    const [key, ...values] = line.trim().split(/\s+/);
    if (!key) {
      continue;
    }
    const v = values.map((x) => Number(x) >>> 0);
    if (key === 'hash') {
      n.hash = BigInt(values[0]);
    } else if (key === 'vertexInput') {
      n.vertexInputs.push(v);
    } else if (key === 'literal') {
      n.literals.push(v);
    } else {
      n[key] = v.length === 1 ? v[0] : v;
    }
  }
  if (n.hash === undefined || n.memExportConstants?.length !== 8 || n.floatConstants?.length !== 8) {
    throw new Error('translator numbers: incomplete');
  }
  return n;
}

// shaders: [{ name: 'ps_<HASH>', glsl: text, numbers: parseNumbers(...) }]. Returns the file (Uint8Array).
export function writePackage(shaders) {
  const encoder = new TextEncoder();
  const entries = shaders.map(({ name, glsl, numbers }) => {
    const m = /^(vs|ps)_([0-9A-F]{16})$/.exec(name);
    const hash = m && BigInt(`0x${m[2]}`);
    if (!m || numbers.hash !== hash) {
      throw new Error(`package: ${name} has the numbers of another shader`);
    }
    const text = encoder.encode(glsl);
    return { hash, stage: m[1] === 'ps' ? 4 : 0, size: text.length, frame: zstdRawFrame(text), mask: boolMask(glsl), numbers };
  });
  entries.sort((a, b) => (a.hash < b.hash ? -1 : a.hash > b.hash ? 1 : 0));
  const dictionary = encoder.encode(DICTIONARY);
  const inputCount = entries.reduce((sum, e) => sum + e.numbers.vertexInputs.length, 0);
  const literalCount = entries.reduce((sum, e) => sum + e.numbers.literals.length, 0);
  const tableOffset = aligned(32 + dictionary.length);
  const infoOffset = tableOffset + 56 * entries.length;
  const infoSize = 24 + 96 * entries.length + 8 * inputCount + 20 * literalCount;
  const dataOffset = aligned(infoOffset + infoSize);
  let dataSize = 0;
  for (const e of entries) {
    e.offset = dataSize;
    dataSize = aligned(dataSize + e.frame.length);
  }
  const out = new Uint8Array(dataOffset + dataSize);
  const view = new DataView(out.buffer);
  const words = (at, list) => list.forEach((w, k) => view.setUint32(at + 4 * k, w >>> 0, true));
  out.set(encoder.encode('BDKG'), 0);
  words(4, [2, entries.length, dictionary.length, tableOffset, dataOffset, infoOffset, infoSize]);
  out.set(dictionary, 32);
  out.set(encoder.encode(PACKAGE_TAG), infoOffset);
  words(infoOffset + 16, [inputCount, literalCount]);
  let inputIndex = 0;
  let literalIndex = 0;
  const inputs = infoOffset + 24 + 96 * entries.length;
  const literals = inputs + 8 * inputCount;
  entries.forEach((e, i) => {
    const at = tableOffset + 56 * i;
    const n = e.numbers;
    view.setBigUint64(at, e.hash, true);
    words(at + 8, [e.offset, e.frame.length, e.size, e.stage, ...e.mask]);
    out.set(e.frame, dataOffset + e.offset);
    words(infoOffset + 24 + 96 * i, [
      n.specConstantsMask, n.vertexFetchMemoryMask, n.textureFetchMask, ...n.memExportConstants, ...n.floatConstants,
      inputIndex, n.vertexInputs.length, literalIndex, n.literals.length, n.shaderFlags,
    ]);
    for (const v of n.vertexInputs) {
      out.set(v.slice(0, 6), inputs + 8 * inputIndex);
      view.setUint16(inputs + 8 * inputIndex + 6, v[6], true);
      inputIndex++;
    }
    for (const l of n.literals) {
      words(literals + 20 * literalIndex, l);
      literalIndex++;
    }
  });
  return out;
}
