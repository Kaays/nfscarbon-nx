// The page's shader step in Node, on an extracted disc, and its result against a package made on the PC:
//   node installer/test/chain.mjs <folder of assemble.sh> <extracted disc, or a folder of shader containers (*.bin)> [deko3d_glsl.bin] [output]
// The two packages are compared shader by shader: the GLSL, the stage, the constants and the numbers of the program's table.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { pathToFileURL } from 'node:url';

const [page, disc, reference, output] = process.argv.slice(2);
if (!disc) {
  console.error('node installer/test/chain.mjs <page folder> <extracted disc> [deko3d_glsl.bin made on the PC] [output]');
  process.exit(1);
}
const load = (file) => import(pathToFileURL(path.resolve(page, file)).href);
const { makeShaderPackage } = await load('lib/game_shaders.js');
const { glslMaker } = await load('lib/glsl.js');
const { parseNumbers, writePackage } = await load('lib/glsl_package.js');
const quiet = { print: () => {}, printErr: () => {} };
const module = await (await load('wasm/game_shaders.mjs')).default({ ...quiet });
const common = new Uint8Array(fs.readFileSync(path.join(page, 'shader_common.h')));
const make = await glslMaker({
  createDxc: (await load('wasm/dxc_web.mjs')).default,
  createSpirvCross: (await load('wasm/spirv_cross.mjs')).default,
  loadPyodide: (await load('pyodide/pyodide.mjs')).loadPyodide,
  pyodideIndex: `${path.resolve(page, 'pyodide')}/`,
  readPy: async (name) => fs.readFileSync(path.join(page, 'py', name), 'utf8'),
});

const list = fs.readdirSync(disc, { recursive: true }).filter((f) => fs.statSync(path.join(disc, f)).isFile());
const files = list.map((name) => ({
  path: name.split(path.sep).join('/'),
  size: fs.statSync(path.join(disc, name)).size,
  read: async (offset, length) => {
    const fd = fs.openSync(path.join(disc, name));
    const bytes = new Uint8Array(length);
    const got = fs.readSync(fd, bytes, 0, length, offset);
    fs.closeSync(fd);
    return bytes.subarray(0, got);
  },
}));
const started = Date.now();
let bytes;
if (files.some((f) => f.path.toLowerCase() === 'default.xex')) {
  const { shaders } = JSON.parse(fs.readFileSync(new URL('../editions.json', import.meta.url), 'utf8'));
  bytes = await makeShaderPackage(module, files, { wanted: Number(process.env.SHADERS || shaders), common, makeGlsl: make },
    (count, read) => console.log(`${count} shaders found, ${(read / 1e6).toFixed(0)} MB read`));
} else {  // containers alone
  const put = (data) => {
    const at = module._malloc(data.length);
    module.HEAPU8.set(data, at);
    return at;
  };
  let count = 0;
  for (const f of files.filter((g) => g.path.endsWith('.bin'))) {
    const data = await f.read(0, f.size);
    count = module._gs_scan(put(data), data.length, data.length);
  }
  const at = put(common);
  const shaders = [];
  for (let i = 0; i < count; i++) {
    const name = module.UTF8ToString(module._gs_name(i));
    if (module._gs_translate(i, at, common.length)) {
      throw new Error(`${name}: ${module.UTF8ToString(module._gs_error())}`);
    }
    shaders.push({
      name, numbers: parseNumbers(module.UTF8ToString(module._gs_numbers())),
      glsl: make(name, module.UTF8ToString(module._gs_hlsl())),
    });
  }
  bytes = writePackage(shaders);
}
console.log(`deko3d_glsl.bin: ${bytes.length} bytes, ${((Date.now() - started) / 1000).toFixed(1)} s`);
if (output) {
  fs.writeFileSync(output, bytes);
}

// Everything a package says, by shader; the zstd program unpacks the PC's frames.
function readPackage(data) {
  const view = new DataView(data.buffer, data.byteOffset, data.length);
  const u32 = (at, n = 1) => Array.from({ length: n }, (_, k) => view.getUint32(at + 4 * k, true));
  const [version, count, dictSize, table, dataAt, info] = u32(4, 6);
  const [inputs] = u32(info + 16);
  const inputsAt = info + 24 + 96 * count;
  const work = fs.mkdtempSync(path.join(os.tmpdir(), 'glsl-'));
  fs.writeFileSync(path.join(work, 'dict'), data.subarray(32, 32 + dictSize));
  const shaders = new Map();
  for (let i = 0; i < count; i++) {
    const at = table + 56 * i;
    const [offset, packed, size, stage, ...mask] = u32(at + 8, 12);
    const run = spawnSync('zstd', ['-dqc', '-D', path.join(work, 'dict')],
      { input: data.subarray(dataAt + offset, dataAt + offset + packed), maxBuffer: 1 << 26 });
    if (run.status !== 0 || run.stdout.length !== size) {
      throw new Error(`shader ${i}: zstd ${run.status} ${run.stderr}`);
    }
    const n = u32(info + 24 + 96 * i, 24);
    shaders.set(view.getBigUint64(at, true).toString(16).padStart(16, '0'), {
      glsl: run.stdout.toString('utf8'), stage, mask, numbers: [...n.slice(0, 19), n[23]],
      inputs: Buffer.from(data.subarray(inputsAt + 8 * n[19], inputsAt + 8 * (n[19] + n[20]))).toString('hex'),
      literals: Buffer.from(data.subarray(inputsAt + 8 * inputs + 20 * n[21], inputsAt + 8 * inputs + 20 * (n[21] + n[22])))
        .toString('hex'),
    });
  }
  fs.rmSync(work, { recursive: true });
  return { version, tag: Buffer.from(data.subarray(info, info + 16)).toString('latin1'), shaders };
}

if (reference) {
  const here = readPackage(bytes);
  const pc = readPackage(fs.readFileSync(reference));
  let different = here.tag === pc.tag && here.version === pc.version ? 0 : 1;
  for (const hash of new Set([...here.shaders.keys(), ...pc.shaders.keys()])) {
    const a = here.shaders.get(hash);
    const b = pc.shaders.get(hash);
    const what = !a ? ['only in the PC\'s'] : !b ? ['only in the page\'s']
      : Object.keys(a).filter((k) => JSON.stringify(a[k]) !== JSON.stringify(b[k]));
    if (what.length) {
      different++;
      console.log(`${hash}: ${what.join(', ')}`);
    }
  }
  console.log(different ? `${different} differences` : `the same ${here.shaders.size} shaders as the PC's package, nothing different`);
  process.exitCode = different ? 1 : 0;
}
