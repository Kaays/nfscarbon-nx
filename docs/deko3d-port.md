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
