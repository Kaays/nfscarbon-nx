// deko3d_glsl.bin from the player's disc, as tools/deko3d_game_shaders.sh makes it on the PC: the shader containers found in
// the game's files and turned into HLSL here (wasm/game_shaders.*), then DXC, SPIRV-Cross and the passes of py/ on several
// workers (shader_worker.js). The program has no shader of the game in it, so without this file it draws nothing.
import { readXexImage } from './xex.js';
import { parseNumbers, writePackage } from './glsl_package.js';
import { t } from './i18n.js';

// Large files are searched in parts. What starts in a part may go on in the next: a packed block is far smaller than this.
const PART = 48 * 1024 * 1024;
const OVERLAP = 16 * 1024 * 1024;

const isExecutable = (file) => file.path.toLowerCase() === 'default.xex';
const isDataFile = (file) => /(^|\/)zzdata0\.bin$/i.test(file.path);

function withBytes(module, bytes, use) {
  const at = module._malloc(bytes.length);
  if (!at) {
    throw new Error('out of memory');
  }
  try {
    module.HEAPU8.set(bytes, at);
    return use(at);
  } finally {
    module._free(at);
  }
}

function unpackLzx(module, compressed, windowBits, size) {
  return withBytes(module, compressed, (from) => {
    const to = module._malloc(size);
    if (!to) {
      throw new Error('out of memory');
    }
    try {
      const error = module._gs_unpack_lzx(from, compressed.length, windowBits, to, size);
      if (error) {
        throw new Error(`default.xex: LZX error ${error}`);
      }
      return module.HEAPU8.slice(to, to + size);
    } finally {
      module._free(to);
    }
  });
}

// Finds the game's shader containers: a few in the executable, the rest in NFS/ZZDATA0.BIN; the other files are only read when
// those two do not have them all. onFound(count, bytes read) reports how far it is.
export async function findShaders(module, files, wanted, onFound = () => {}) {
  module._gs_clear();
  const xex = files.find(isExecutable);
  const { image } = await readXexImage(await xex.read(0, xex.size), async (compressed, bits, size) =>
    unpackLzx(module, compressed, bits, size));
  let read = image.length;
  let count = withBytes(module, image, (at) => module._gs_scan(at, image.length, image.length));
  onFound(count, read);
  const others = files.filter((f) => f !== xex).sort((a, b) => isDataFile(b) - isDataFile(a) || b.size - a.size);
  for (const file of others) {
    for (let offset = 0; offset < file.size && count < wanted; offset += PART) {
      const bytes = await file.read(offset, Math.min(PART + OVERLAP, file.size - offset));
      count = withBytes(module, bytes, (at) => module._gs_scan(at, bytes.length, Math.min(PART, bytes.length)));
      read += Math.min(PART, bytes.length);
      onFound(count, read);
    }
    if (count >= wanted) {
      break;
    }
  }
  return count;
}

// module: wasm/game_shaders.*; common: shader_common.h (bytes); makeGlsl(name, hlsl) -> Promise<GLSL text>.
export async function makeShaderPackage(module, files, { wanted, common, makeGlsl }, onFound, onMade = () => {}) {
  const count = await findShaders(module, files, wanted, onFound);
  if (count < wanted) {
    throw new Error(t('shadersMissing', { count, total: wanted }));
  }
  const text = (pointer) => module.UTF8ToString(pointer);
  const work = [];
  withBytes(module, common, (at) => {
    for (let i = 0; i < count; i++) {
      const name = text(module._gs_name(i));
      if (module._gs_translate(i, at, common.length)) {
        throw new Error(`${name}: ${text(module._gs_error())}`);
      }
      work.push({ name, hlsl: text(module._gs_hlsl()), numbers: parseNumbers(text(module._gs_numbers())) });
    }
  });
  module._gs_clear();
  let made = 0;
  onMade(0, count);
  const shaders = await Promise.all(work.map(async ({ name, hlsl, numbers }) => {
    const glsl = await makeGlsl(name, hlsl);
    onMade(++made, count);
    return { name, glsl, numbers };
  }));
  return writePackage(shaders);
}
