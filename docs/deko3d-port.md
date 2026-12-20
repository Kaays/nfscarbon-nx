# The deko3d renderer at Direct3D level (work in progress, branch `deko3d`)

## Why

At stock clocks (CPU 1020 / GPU 460.8 / RAM 1331 MHz, 720p) a race frame takes 45-48 ms of GPU, and the CPU side is
loaded too: the ring thread that reads the game's PM4 command list back ("GPU Commands", 45-60 % of a core) and the
game's own Direct3D, which writes that list. Need for Speed: Most Wanted's port (StevensND/nfsmw-nx, GPL-3.0) went
from the same design to a renderer at Direct3D level in its version 2.0.0, and races now hold 30 FPS at stock clocks.

That renderer comes from [renut_nx_ultimate_base](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base) by
ChanseyIsTheBest (GPL-3.0; its SDK parts BSD-3-Clause), which adapts reNut's renderer and plume to the Switch and
draws with deko3d. It replaces the game's Direct3D functions: the game no longer writes a command list, and the
renderer receives each draw with its state. Most Wanted's layer on top of it hooks 26 of the game's Direct3D
functions. Code taken from these projects keeps its license and is credited in THIRD_PARTY_NOTICES.md when it lands.

## Carbon's Direct3D

Carbon links XDK 2.0.4011 (Most Wanted 2.0.2135, the base's reference game Beautiful Katamari 2.0.5632). Its
shader containers have the newer 0x102A11xx form, as in the base, not Most Wanted's 0x102A0E0x.

The addresses of the functions to replace were found in Carbon's own image:

- by exact signature with the base's tables (tools/xdk_sigmatch.py there, its `struct` mask) where the code is
  the same: 31 functions, the helpers (locks, reference counts, texture creation, InsertCallback,
  D3DResource_Destroy);
- otherwise by the GPU packets each function builds (DRAW_INDX, INDIRECT_BUFFER, EVENT_WRITE_SHD / _ZPD,
  SET_BIN_MASK / SELECT), its arguments and its callers.

Map (USA addresses; "?" = not confirmed on the console). Three trace runs on 2026-12-20:

| Most Wanted hook | Carbon | How it was confirmed |
|---|---|---|
| DrawVertices 82593A10 | 826DECF8 | trace: quad lists, count 4 |
| DrawIndexedVertices 82593C50 | 826DF0E8 | trace: triangle lists, ~2000 per race frame |
| BeginVertices 825932D8 | 826DE220 | trace: (prim, count, stride) |
| BeginIndexedVertices 82593600 | 826DE6C8 | trace: quad lists from one game caller, rare |
| ClearF 8259A500 | 826F3EB0 | trace: flags 0x3F, rect, color, Z |
| Resolve 82592538 | 826F4860 | trace: flags 0x300, rect, dest texture |
| Swap 825989D8 | 826E3A28 | VdSwap returns into it; (dev, the two front buffers in turn) |
| SyncToPresentationInterval 82598868 | 826E3510 | trace: once per frame just before Swap, queues a GPU interrupt |
| FlushState 825A40C0 | inlined in each draw (826FCDE8 and helpers) | trace: called by the draws when state is dirty |
| D3DDevice_SetTexture? | 826E3098 | trace: ~250 per frame, (dev, sampler, texture, dirty bit) |
| CreatePixelShader 8259BC90 | 826E5498 | trace: the effect loader at load time; object type 7, microcode at +0x18 |
| CreateVertexShader 8259C038 | 826E5900 | trace: same caller; object of 0x368, microcode at +0x20 |
| CreateVertexDeclaration 8259C470 | 826E5D38 | trace: element list ending at stream 0xFF |
| D3DResource_Destroy 82594C70 | 826DCCB8 | signature, trace |
| UnlockRect inner 82595170 | 826DD0B8 | trace: same count as D3DSurface_UnlockRect |
| InsertCallback 82597D48 | 826DC320 | signature, trace |
| CBlocker_Check 825A5D18 | 826E0250 | src/ring_wait_hook.cpp already hooks it (sleep instead of spin) |
| ring submission 82596C18, fence 82596F90 | 826DB3D0, 826DB748 | trace |
| BeginTiling 825992F0, EndTiling 82599680 | 826F19A8, 826F1F08 | trace: once per frame each, 1280x368 tiles; the per-tile ClearF / Resolve calls come from them |
| BeginZPass 825999D8, EndZPass 82599A88 | 826F23C0?, 826F2650? | never called in the runs: Carbon may not use them |
| CreateDevice 825A1658 | 826E0328 (inner 826FFAA0) | trace: once at boot with (0, 1, 0, 1, parameters, device pointer) |
| query 8258EA28, 8258F670 | 826EF1B8?, 826EF3B8? | the sun's flare in Most Wanted; never called in Carbon's runs |

## Steps

1. **Trace** (`app/src/d3d_trace_hook.cpp`, `nfscarbon_d3d_trace = true`): every candidate is wrapped, counted and
   its first calls logged with arguments and return address. The game is not changed. This confirms the map.
2. Carbon's Direct3D structures (the device layout of 2.0.4011), as Most Wanted's `d3d_nfsmw.h` does for 2.0.2135.
3. The renderer behind a setting, the current renderer staying the default: menus, then races.
4. Shaders: the installer page's translation (XenosRecomp, DXC, SPIRV-Cross) and uam on the console.
5. A new PGO profile once the renderer is in place.

## Before the new renderer becomes the default

Each fix made in the current renderer is checked again with the new one, and carried over where it is still needed:

- the second headlight that jumps to another racer for 1-2 frames (the race flash, `carbon_gpu_headlight_guard`);
- shadows;
- reflections and mirrors (their quality is not lowered);
- resolves: the picture-in-picture box and the people that went missing with redundant resolves skipped;
- the road texture that vanishes for 1-2 s (still open in the current renderer).

The hooks outside the renderer (audio, video, render mode, LOD bias, options menu, frame handoff) do not depend on
it. The ring-space wait hook has no use without the ring.
