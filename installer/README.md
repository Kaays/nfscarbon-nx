# nfscarbon-nx installer page

Makes the Nintendo Switch package of nfscarbon-nx from the player's own Xbox 360 copy of Need for Speed: Carbon
(a disc image or the extracted disc), entirely in the browser: the game files are never uploaded.

1. Identifies the edition by the SHA-1 of `default.xex` (`editions.json`, the same table as the README).
2. Downloads the release zip of that edition from this site, checks its SHA-256 (`release/manifest.json`) and
   takes what is in it (`nfscarbon.nro`, `nfscarbon.toml`, `pipeline_seed.bin`).
3. Makes `deko3d_glsl.bin`, the game's shaders for the Switch: finds them in the player's files (84 in every edition) and
   takes them through the same steps as `tools/deko3d_game_shaders.sh` on the PC. The program has none of them in it.
4. Copies the game files into `game_root/` (full package), or leaves them out (update).
5. Streams the zip to disk through the service worker, so a package of several GB never has to fit in memory.

## The shaders in the browser

| Step | Here | On the PC |
|---|---|---|
| Finding them: default.xex unpacked, then it and `NFS/ZZDATA0.BIN` searched (the other files only if some are missing) | `lib/xex.js`, `lib/game_shaders.js`, `wasm/game_shaders.*` | `tools/find_shaders.cpp`, the same search (`tools/shader_containers.h`) |
| Xbox 360 microcode to HLSL: XenosRecomp | `wasm/game_shaders.*` | the same code and options |
| HLSL to SPIR-V: DXC v1.8.2407 | `wasm/dxc_web.*` | the same version and arguments |
| SPIR-V to GLSL: SPIRV-Cross, `tools/deko3d_glsl.py`, `tools/deko3d_glsl_opt.py` | `wasm/spirv_cross.*`, the same two files run by Pyodide | the same |
| `deko3d_glsl.bin` | `lib/glsl_package.js`, not compressed | `tools/deko3d_shader_package.py`, compressed |

So the shaders are the same, byte for byte, whichever way they are made: `test/chain.mjs` checks it against a package made on
the PC. The WebAssembly modules are in the repository; `wasm/src/build_wasm.sh` builds them, and has to be run again
(`game_shaders`) after a change to XenosRecomp or to the search. A change that makes older packages unusable also raises the tag
(`docs/MAINTAINING.md`).

## Frame generation

Step 4 is separate from the package: `lib/lsfg.js` makes the shaders of the optional frame generation from the player's own
`Lossless.dll` and saves them as `nfscarbon-nx-lsfg.zip` (`nfscarbon-nx/lsfg/Cache/{Performance,Quality}/`). Lossless Scaling 3.3.0 and
later only have the Direct3D form of them, which `lib/lsfg_dxbc.js` translates first.

## Deployment

`.github/workflows/installer-pages.yml` publishes this folder on GitHub Pages. The release files are not stored in
the repository: each deployment downloads them from a release of this repository, writes `release/manifest.json`
with their SHA-256 (`tools/make_manifest.mjs`), puts the page together (`tools/assemble.sh`) and publishes it. It runs when a release is
published, and by hand from the Actions tab; not on a push, so a page made for the next release does not go out with the
files of the last one. Settings > Pages > Source must be
"GitHub Actions".

A new edition needs its line in `editions.json` and its zip in the release (`tools/package_release.sh`).

## Testing locally

```sh
bash tools/package_release.sh                      # the zips, from out/regions (or download those of a release)
mkdir -p installer/release && cp out/regions/nfscarbon-nx-*.zip installer/release/
node installer/tools/make_manifest.mjs test
bash installer/tools/assemble.sh /tmp/nfscarbon-page      # an empty folder
python3 installer/tools/serve.py /tmp/nfscarbon-page      # http://localhost:8080/ in Chrome, Edge or Firefox
```

Without a browser, the shaders alone, compared with a package made on the PC:

```sh
node installer/test/chain.mjs /tmp/nfscarbon-page <folder of the extracted disc> [deko3d_glsl.bin of the PC]
```

## Credits

The download path (service worker, streaming zip writer), the disc image and XEX readers and the way the shaders are made in a
browser come from [nfsmw-nx-installer](https://github.com/StevensND/nfsmw-nx-installer) by StevensND, under GPL-3.0; see
`NOTICES.md`.
