# Third-party notices

| Component | Where | License |
|---|---|---|
| [nfsmw-nx-installer](https://github.com/StevensND/nfsmw-nx-installer) by StevensND: XDVDFS disc image reader and streaming ZIP writer (unchanged), service worker (adapted), XEX reader, the structure of the page, worker and package builder, and the shader steps, which it has from [renut_nx_ultimate_installer](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_installer) by ChanseyIsTheBest (adapted) | `lib/iso.js`, `lib/zip.js`, `lib/xex.js`, `lib/glsl.js`, `lib/glsl_package.js`, `sw.js`, `app.js`, `worker.js`, `lib/installer.js`, `wasm/src/` | GPL-3.0 |
| Shader tools of [nfsmw-nx](https://github.com/StevensND/nfsmw-nx) and [renut_nx_ultimate_base](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base) (`tools/deko3d_glsl.py`, `tools/deko3d_glsl_opt.py`) | `py/` | GPL-3.0 |
| [XenosRecomp](https://github.com/hedge-dev/XenosRecomp) by hedge-dev and contributors, the copy in `app/thirdparty/reblue-XenosRecomp` | `wasm/game_shaders.*`, `shader_common.h` | MIT |
| [fmt](https://github.com/fmtlib/fmt), [xxHash](https://github.com/Cyan4973/xxHash) by Yann Collet | `wasm/game_shaders.*` | MIT, BSD-2-Clause |
| [libmspack](https://www.cabextract.org.uk/libmspack/) by Stuart Caie (LZX), unmodified; `wasm/src/build_wasm.sh` rebuilds the module with another version | `wasm/game_shaders.*` | LGPL-2.1 |
| [DirectXShaderCompiler](https://github.com/microsoft/DirectXShaderCompiler) v1.8.2407, unmodified, with SPIRV-Tools and SPIRV-Headers | `wasm/dxc_web.*` | University of Illinois/NCSA (LLVM); Apache-2.0; MIT |
| [SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross) by The Khronos Group and contributors, unmodified | `wasm/spirv_cross.*` | Apache-2.0 |
| LSFG shader preparer of [blacklight_reswitch](https://github.com/lemasterxar5/blacklight_reswitch) and [celosia-nx](https://github.com/lemasterxar5/celosia-nx) by lemasterxar5, as in nfsmw-nx-installer, with StevensND's reader for Lossless Scaling 3.3.0 and later: [lsfg-deko3d](https://github.com/PalindromicBreadLoaf), SPIRV-Cross and devkitPro [uam](https://github.com/devkitPro/uam) 1.1.0. It reads the player's own `Lossless.dll` in the browser; that file and its shaders are not in this repository | `lib/lsfg.js`, `lib/lsfg_dxbc.js`, `wasm/lsfgprep-bundle.js` | GPL-3.0 (lsfg-deko3d: GPL-3.0-or-later; SPIRV-Cross: Apache-2.0; uam: zlib; Mesa: MIT) |
| [Pyodide](https://github.com/pyodide/pyodide) 0.27.7 (CPython 3.12 and its standard library), added when the page is published | `pyodide/` | MPL-2.0; PSF-2.0 |
| Runtime of [Emscripten](https://emscripten.org) | `wasm/*.mjs`, `wasm/*.wasm` | MIT |

The licenses of the software inside the package (the NRO and its libraries) are in the repository's
`THIRD_PARTY_NOTICES.md`, with the source code at https://github.com/Kaays/nfscarbon-nx.
