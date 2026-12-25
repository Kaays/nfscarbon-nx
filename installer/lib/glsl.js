// One shader's HLSL to the GLSL the console compiles, with the PC chain's own tools (tools/deko3d_game_shaders.sh): DXC and
// SPIRV-Cross built from the same sources (wasm/), and tools/deko3d_glsl.py and tools/deko3d_glsl_opt.py as they are, run by
// Pyodide. The order of the steps follows nfsmw-nx-installer's lib/chain.js and lib/py.js (StevensND, after ChanseyIsTheBest's
// renut_nx_ultimate_installer), GPL-3.0.
const quiet = () => ({ print: () => {}, printErr: () => {} });

// readPy(name) -> Promise<text of py/name>. Returns glsl(name, hlsl) -> text; it throws when a step refuses the shader.
export async function glslMaker({ createDxc, createSpirvCross, loadPyodide, pyodideIndex, readPy }) {
  const [dxc, cross, python] = await Promise.all([
    createDxc(quiet()), createSpirvCross(quiet()), loadPyodide({ indexURL: pyodideIndex }),
  ]);
  python.FS.mkdirTree('/py');
  for (const name of ['deko3d_glsl.py', 'deko3d_glsl_opt.py']) {
    python.FS.writeFile(`/py/${name}`, await readPy(name));
  }
  python.runPython(`
import sys
sys.path.insert(0, '/py')
import deko3d_glsl, deko3d_glsl_opt
def _passes(text, stage, name):
    text, _ = deko3d_glsl.convert(text, stage, deko3d_glsl.DEFAULT_UBO_MAP, 'handle')
    return deko3d_glsl_opt.optimise(text, deko3d_glsl_opt.DEFAULT, stage, name)
`);
  const passes = python.globals.get('_passes');
  const encoder = new TextEncoder();
  return (name, hlsl) => {
    const vertex = name.startsWith('vs_');
    const source = encoder.encode(hlsl);
    const at = dxc._malloc(source.length + 1);
    dxc.HEAPU8.set(source, at);
    dxc.HEAPU8[at + source.length] = 0;
    const size = dxc._dxc_compile(at, source.length, vertex ? 0 : 1);
    dxc._free(at);
    if (size < 0) {
      throw new Error(`${name}: DXC (${size}) ${dxc.UTF8ToString(dxc._dxc_messages()).slice(0, 300)}`);
    }
    const spirv = dxc._dxc_spirv();
    cross.FS.writeFile('/shader.spv', dxc.HEAPU8.slice(spirv, spirv + size));
    const code = cross.callMain(['/shader.spv', '--version', '460', '--vulkan-semantics', '--relax-nan-checks',
                                 '--output', '/shader.glsl']);
    if (code) {
      throw new Error(`${name}: SPIRV-Cross (${code})`);
    }
    return passes(cross.FS.readFile('/shader.glsl', { encoding: 'utf8' }), vertex ? 'vert' : 'frag', name.slice(3));
  };
}
