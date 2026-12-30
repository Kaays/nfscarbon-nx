// Lossless.dll -> the shaders of the optional frame generation (LSFG), made in the browser from the player's own copy of
// Lossless Scaling. From nfsmw-nx-installer's lib/lsfg.js (StevensND), after the installers of blacklight_reswitch and celosia-nx
// (lemasterxar5), GPL-3.0; only the comments are changed.
// The preparer (wasm/lsfgprep-bundle.js: lsfg-deko3d, SPIRV-Cross and devkitPro uam 1.1.0 as WebAssembly) runs in a worker made
// from memory (Blob). Files without SPIR-V shaders (Lossless Scaling 3.3.0 and later) go through lib/lsfg_dxbc.js first. The
// game reads <its folder>/lsfg/Cache/{Performance,Quality} when sdmc:/config/lsfg/Cache/Deko3D has none
// (app/renut/renut_engine/gpu/backend/lsfg_present.cpp).
import { withSpirv } from './lsfg_dxbc.js';

function workerBody() {
  /* global createLsfgPrep */
  let module = null;
  onmessage = async (event) => {
    const { dll, wasm } = event.data;
    try {
      if (!module) {
        module = await createLsfgPrep({ wasmBinary: wasm, print: () => {}, printErr: (m) => postMessage({ type: 'log', text: m }) });
      }
      const M = module;
      M.FS.writeFile('/Lossless.dll', new Uint8Array(dll));
      const result = {};
      for (const [label, perf] of [['Performance', 1], ['Quality', 0]]) {
        postMessage({ type: 'step', mode: perf ? 'performance' : 'quality' });
        const out = '/out/' + label;
        try {
          M.FS.mkdirTree(out);
        } catch (e) {
          // exists
        }
        const rc = M.ccall('lsfgprep_run', 'number', ['string', 'string', 'number'], ['/Lossless.dll', out, perf]);
        if (rc !== 0) {
          throw new Error(M.UTF8ToString(M.ccall('lsfgprep_error', 'number', [], [])) || 'code ' + rc);
        }
        result[label] = M.FS.readdir(out).filter((n) => n !== '.' && n !== '..').map((n) => ({ name: n, data: M.FS.readFile(out + '/' + n) }));
      }
      postMessage({ type: 'done', result });
    } catch (e) {
      postMessage({ type: 'error', text: String((e && e.message) || e) });
    }
  };
}

function wasmBytes() {
  const s = atob(self.LSFGPREP.wasm);
  const b = new Uint8Array(s.length);
  for (let i = 0; i < s.length; i++) {
    b[i] = s.charCodeAt(i);
  }
  return b.buffer;
}

let bundle = null;
function loadBundle() {
  bundle ??= new Promise((resolve, reject) => {
    if (self.LSFGPREP) {
      resolve();
      return;
    }
    const script = document.createElement('script');
    script.src = './wasm/lsfgprep-bundle.js';
    script.onload = () => (self.LSFGPREP ? resolve() : reject(new Error('missing')));
    script.onerror = () => reject(new Error('missing'));
    document.head.appendChild(script);
  });
  return bundle;
}

let running = null;

// file: the chosen Lossless.dll. onStep(mode) for each mode. Resolves to [{ path: 'lsfg/Cache/<Mode>/<name>', data }].
// Errors: 'notDll', 'missing', 'lossless_version: ...' (a file without the shaders it needs), or the preparer's own
// message.
export async function prepareLsfg(file, onStep) {
  let dll = await file.arrayBuffer();
  const head = new Uint8Array(dll, 0, Math.min(2, dll.byteLength));
  if (dll.byteLength < 1024 || head[0] !== 0x4d || head[1] !== 0x5a) {
    throw new Error('notDll');
  }
  dll = withSpirv(new Uint8Array(dll)).buffer;
  await loadBundle();
  running?.terminate();
  const source = self.LSFGPREP.js + '\n;(' + workerBody.toString() + ')();\n';
  const url = URL.createObjectURL(new Blob([source], { type: 'text/javascript' }));
  const worker = new Worker(url);
  running = worker;
  try {
    return await new Promise((resolve, reject) => {
      worker.onmessage = ({ data: m }) => {
        if (m.type === 'step') {
          onStep(m.mode);
        } else if (m.type === 'log') {
          console.log('[lsfgprep]', m.text);
        } else if (m.type === 'error') {
          reject(new Error(m.text));
        } else if (m.type === 'done') {
          const files = [];
          for (const mode of ['Performance', 'Quality']) {
            for (const f of m.result[mode]) {
              files.push({ path: `lsfg/Cache/${mode}/${f.name}`, data: f.data });
            }
          }
          resolve(files);
        }
      };
      worker.onerror = (e) => reject(new Error(e.message || 'worker error'));
      const wasm = wasmBytes();
      worker.postMessage({ dll, wasm }, [dll, wasm]);
    });
  } finally {
    worker.terminate();
    URL.revokeObjectURL(url);
    if (running === worker) {
      running = null;
    }
  }
}
