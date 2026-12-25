# Third-party notices

nfscarbon-nx is built on the work of other projects. Their licenses apply to their code and to the parts of this
repository derived from it.

## Projects this port is derived from

| Project | Used for | License |
|---|---|---|
| [nfs-carbon-recomp](https://github.com/Sampreeth004/nfs-carbon-recomp) by Sampreeth004 | Need for Speed: Carbon's recompilation: `app/nfscarbon_manifest.toml`, hooks in `app/src`, `app/src/guest_gpu.cpp` (from its renderer's `gpu_system.cpp`), `tools/direct_calls.py`, `tools/find_fingerprints.py`. Its Vulkan renderer drew the game up to v1.1.0 and is no longer in the tree | No license file; its renderer is derived from GPL-3.0 code (nfsmw-nx, nfsmw-android) |
| [nfsmw-nx](https://github.com/StevensND/nfsmw-nx) by StevensND | The Switch port this one is based on: `sdk/` (Horizon layer; later `sdk/src/ui/switch_code_blocks.cpp` and the 2 MB alignment and latency test in `sdk/src/core/guest_memory_switch.cpp`, which its authors credit to the kameo-nx and Torchlight ports), `app/src/small_alloc.cpp` (from its `blur_small_alloc.cpp`), `sdk/src/ui/switch_vulkan_stubs.c`, the deko3d renderer as it carries it (below), the game menu, its texts, the update from the console and the four-core mode in `app/src/menu` (which it has from renut_nx_ultimate_base and the ports that one names: blur-nx, banjo-nx, sa2-nx, pgr3-nx, pgr4-nx, tekken6-nx and others; the left stick's response is RandomTask-1's), `tools/switch`, `tools/fetch_thirdparty.py`, `tools/fase1_extraer.py`, parts of `app/src`, `tools/args_in_registers/args_in_registers.*` (from its SDK) | GPL-3.0 (SDK changes BSD-3-Clause) |
| [NFSMW Recompiled](https://github.com/madelrandel-blip/NFSMW-Recompiled) by madelrandel-blip | The recompilation project nfsmw-nx started from, through which parts of `app/` and the tools come | GPL-3.0 |
| [nfsmw-nx-installer](https://github.com/StevensND/nfsmw-nx-installer) by StevensND | The installer page in `installer/`: disc image reader, streaming ZIP writer, service worker and the structure of the page (`installer/NOTICES.md`) | GPL-3.0 |
| [NFS-Carbon-NX](https://github.com/zofo007/NFS-Carbon-NX) by zofo007 | `app/src/video_hook.cpp`, `app/src/video_wmv3.*`, the audio sample unpack (mode 1) in `app/src/audio_native.cpp`, `app/src/lod_bias_hook.cpp` | GPL-3.0 |
| [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk) by Tom Clay, with portions from [Xenia](https://xenia.jp) (Ben Vanik and the Xenia contributors) | `sdk/`: code generator, Xbox 360 kernel and runtime | BSD-3-Clause (`sdk/LICENSE`) |

The Horizon (Switch) layer added to `sdk/` is under the SDK's BSD-3-Clause license, so it can be reused by other ports.
The rest of this repository is GPL-3.0 (`LICENSE`). Versions up to v1.1.0 also linked
[mesa-switch](https://github.com/danfromtico/mesa-switch) (danfromtico, NaGaa95; Mesa's MIT); it is not used any more.

## Libraries

Libraries used by the SDK, the NRO and the code generator, fetched from the submodules of ReXGlue SDK v0.10.0
(`tools/fetch_thirdparty.py`):

| Library | License |
|---|---|
| [FFmpeg](https://ffmpeg.org) (libavcodec, libavutil: the WMV3 decoder for the cutscenes), from `wmarti/FFmpeg` at `0604b464c7cb` | LGPL-2.1-or-later (configured without GPL parts) |
| [libmspack](https://www.cabextract.org.uk/libmspack/) by Stuart Caie (LZX decompression) | LGPL-2.1 |
| [glslang](https://github.com/KhronosGroup/glslang) (code generator's build only, as the next three) | BSD-3-Clause and others (see its LICENSE.txt) |
| [SPIRV-Tools](https://github.com/KhronosGroup/SPIRV-Tools) | Apache-2.0 |
| [SPIRV-Headers](https://github.com/KhronosGroup/SPIRV-Headers), [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) | MIT, Apache-2.0 |
| [Vulkan Memory Allocator](https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator) | MIT |
| [fmt](https://github.com/fmtlib/fmt), [spdlog](https://github.com/gabime/spdlog) | MIT |
| [xxHash](https://github.com/Cyan4973/xxHash) | BSD-2-Clause |
| [SIMDe](https://github.com/simd-everywhere/simde) | MIT |
| [toml++](https://github.com/marzer/tomlplusplus) | MIT |
| [Dear ImGui](https://github.com/ocornut/imgui) | MIT |
| Fonts of the game menu, from Dear ImGui's `misc/fonts`, built into the NRO: [Roboto](https://github.com/googlefonts/roboto) Medium by Christian Robertson, [Cousine](https://fonts.google.com/specimen/Cousine) by Steve Matteson, [Karla](https://github.com/googlefonts/karla) by Jonathan Pinhorn, [ProggyTiny](https://github.com/bluescan/proggyfonts) by Tristan Grimmer | Apache-2.0 (Roboto, Cousine), SIL OFL 1.1 (Karla), MIT (ProggyTiny) |
| [curl](https://curl.se) and [zlib](https://zlib.net), linked from devkitPro (`switch-curl`), for the update from the console | curl license (MIT-style); zlib |
| [JSON for Modern C++](https://github.com/nlohmann/json) by Niels Lohmann | MIT |
| [o1heap](https://github.com/pavel-kirienko/o1heap) | MIT |
| [utfcpp](https://github.com/nemtrif/utfcpp) | BSL-1.0 |
| [CLI11](https://github.com/CLIUtils/CLI11) | BSD-3-Clause |
| AES-128 by LuoPeng (`thirdparty/aes_128`) | MIT |
| [libnx](https://github.com/switchbrew/libnx) and the devkitA64 runtime (newlib, libstdc++) | ISC; newlib and GCC runtime licenses |

### The deko3d renderer

`docs/deko3d-port.md`. Vendored in `app/thirdparty/` as
[nfsmw-nx](https://github.com/StevensND/nfsmw-nx) 2.0.0 carries them, with their license files:

| Library | License |
|---|---|
| [plume](https://github.com/renderbag/plume) by renderbag and contributors, with the deko3d back end of [renut_nx_ultimate_base](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base) (ChanseyIsTheBest) and nfsmw-nx (`app/thirdparty/plume`; its `contrib/` keeps volk, Vulkan-Headers and Vulkan Memory Allocator under their own licenses) | MIT |
| [uam](https://github.com/devkitPro/uam) by fincs, the patched copy those projects use (`app/thirdparty/uam`; `mesa-imported/` is Mesa's code) | zlib-style (`LICENSE`); Mesa's files MIT |
| [deko3d](https://github.com/devkitPro/deko3d) by fincs, linked from devkitPro | zlib |
| [reNut](https://github.com/masterspike52/reNut)'s renderer (masterspike52), in the base renderer of [renut_nx_ultimate_base](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base) by ChanseyIsTheBest, as nfsmw-nx 2.0.0 carries it (`app/renut`; its XenosRecomp shader parts are MIT) | GPL-3.0 |
| [blacklight_reswitch](https://github.com/lemasterxar5/blacklight_reswitch) by lemasterxar5, after [celosia-nx](https://github.com/lemasterxar5/colosia-nx); lsfg-deko3d by PalindromicBreadLoaf (its runtime subset, from NaGaa95's Cemu-nx 1.3.3), as renut_nx_ultimate_base and nfsmw-nx carry them | Frame generation: `app/thirdparty/lsfg-deko3d`, `app/renut/renut_engine/gpu/backend/lsfg_present.cpp`, `tools/lsfg_prepare.mjs`. The shaders are Lossless Scaling's (THS): not in this repository and never distributed; each player makes the files from their own copy | GPL-3.0-or-later (lsfg-deko3d), GPL-3.0 |
| [XenosRecomp](https://github.com/hedge-dev/XenosRecomp) by hedge-dev and contributors, the reblue copy nfsmw-nx carries (`app/thirdparty/reblue-XenosRecomp`), with its bundled [zstd](https://github.com/facebook/zstd) (BSD), [xxHash](https://github.com/Cyan4973/xxHash) (BSD-2-Clause) and [smol-v](https://github.com/aras-p/smol-v) (MIT) | MIT |
| [SMAA](https://github.com/iryoku/smaa) by Jorge Jimenez, Jose I. Echevarria, Belen Masia, Fernando Navarro and Diego Gutierrez (`app/thirdparty/smaa`) | MIT |

The shader chain's PC tools are fetched and built by `tools/deko3d_tools.sh` into `out/` (never committed):
[DXC](https://github.com/microsoft/DirectXShaderCompiler) as prebuilt by [renderbag/dxc-bin](https://github.com/renderbag/dxc-bin)
(University of Illinois/NCSA Open Source License, LLVM), [SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross)
(Apache-2.0) and uam above. `tools/deko3d_host_shader.py`, `tools/deko3d_glsl.py`, `tools/deko3d_shaders.py`, `tools/deko3d_glsl_opt.py` and
`tools/deko3d_shader_package.py` come from nfsmw-nx (GPL-3.0). `tools/xenos_recomp/` builds XenosRecomp (above) with the SDK's
[fmt](https://github.com/fmtlib/fmt) (MIT) and the DXC above.

Carbon's layer for the renderer (`app/src/deko3d/`) is based on nfsmw-nx's `src/nfsmw_motor` (StevensND, GPL-3.0),
rewritten for Carbon's addresses and objects; `app/cmake/deko3d_engine.cmake` on its `cmake/banjo_renut_gpu.cmake`.
`sdk/include/rex/banjo_switch_default.h` is nfsmw-nx's SDK file; the renderer's thread helpers added to
`sdk/src/core/threading_switch.*` follow that SDK's functions of the same names (BSD-3-Clause, as the SDK changes).

### FFmpeg and libmspack (LGPL)

This port modifies these files of the SDK's third-party tree; the modified copies are in `sdk/thirdparty`:

- `FFmpeg/libavcodec/fft_template.c` and `FFmpeg/libavcodec/mdct_template.c`
- `FFmpeg/config.h`, plus `FFmpeg/config_switch_aarch64.h` and `FFmpeg/config_nfsmw_wmv3.h` (new): the configuration
  for AArch64 Horizon and for a build limited to the WMV3 decoder
- `ffmpeg-overlay/codec_list.c`: registers the WMV3 decoder
- `CMakeLists.txt`: builds the libraries for the Switch

The rest of FFmpeg and libmspack is the unmodified upstream source at the commits pinned by ReXGlue SDK v0.10.0.
Everything needed to rebuild and relink the NRO with a modified version of either library is in this repository and
in [README.md](README.md#build-from-source).

## Trademarks

Need for Speed and Need for Speed: Carbon are trademarks of Electronic Arts Inc. Nintendo Switch is a trademark of
Nintendo. Xbox 360 is a trademark of Microsoft. This project is not affiliated with or endorsed by any of them.
