// One worker of the shader translation (lib/glsl.js): worker.js starts several, since each tool runs on one thread.
import createDxc from './wasm/dxc_web.mjs';
import createSpirvCross from './wasm/spirv_cross.mjs';
import { loadPyodide } from './pyodide/pyodide.mjs';
import { glslMaker } from './lib/glsl.js';

async function readPy(name) {
  const response = await fetch(new URL(`./py/${name}`, import.meta.url));
  if (!response.ok) {
    throw new Error(`py/${name}: HTTP ${response.status}`);
  }
  return response.text();
}

const ready = glslMaker({
  createDxc, createSpirvCross, loadPyodide, pyodideIndex: new URL('./pyodide/', import.meta.url).href, readPy,
});
// { name, hlsl } -> { name, glsl } or { name, error }
self.onmessage = async ({ data: { name, hlsl } }) => {
  try {
    const make = await ready;
    postMessage({ name, glsl: make(name, hlsl) });
  } catch (error) {
    postMessage({ name, error: error.message || String(error) });
  }
};
