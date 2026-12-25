# The deko3d renderer at Direct3D level

The only renderer since 2026-12-23. The sections below follow the work in order: where they speak of a default or current
renderer, `DEKO3D=on` or `nfscarbon_renderer`, they mean the first one (Vulkan on Mesa's NVK, `app/renderer`), which was still
there then ("The first renderer is gone", at the end).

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
| DrawVerticesUP 82593588 | 826DE6C8 | trace: quad lists from one game caller, rare; read 2026-12-21: BeginVertices 826DE220 + memcpy + the ring's end, so it goes through BeginVertices' hook (it was listed as BeginIndexedVertices) |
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

## Carbon's layer (design, 2026-12-21)

The model is Most Wanted's (`RENUT_GAME_D3D`, nfsmw-nx's `src/nfsmw_motor`): Carbon's own D3D keeps running and its
setters keep the device; the renderer's native D3D runtime is not built. Only what talks to the GPU is replaced, by
hooks at Carbon's addresses (USA addresses; the codegen translates them for each edition):

- **Draws** (DrawIndexedVertices 826DF0E8, DrawVertices 826DECF8, Begin/EndVertices 826DE220/826DE6B8,
  BeginIndexedVertices 826DE710): the device's snapshot and the call go to the render thread (`QueueDraw`) in place of
  the DRAW_INDX. Carbon's FlushState is inlined in each draw (read in DrawIndexedVertices):
  - `m_Pending[0]` / `[1]`, the VS / PS float constant groups: 826FBF38 (register 0x4000 from +0x700, 0x4400 from
    +0x1700);
  - `[2]`: 826FCDE8 first when bits 17-20 are set (returns the mask: it may add work), 826FB800 for the predicated
    bits (`+0x28`, with HiControl), then 826FBB98 for the control (0x2200), program (0x2180), destination (0x2000)
    and values (0x2100) packets;
  - `[3]`: 826FBDD8 for the fetch constants (low word), the tessellator packet (0x2280);
  - `[4]`: the misc (0x2300) and point (0x2380) packets, 826FBC58 (six bits: the clip planes?), the bools (0x4900).
  First version: the original draw runs after the snapshot is taken from the state it leaves (its packets go to a ring
  nobody reads), with the masks it clears noted for the queue (`NoteFlushedConstantGroups`, `NoteFlushedTags`). Later,
  as Most Wanted does, only the helpers that change the device (826FCDE8 to be read) and no packets.
- **Ring and fences**: RingSubmit 826DB3D0 does nothing (nobody reads the ring); after Fence 826DB748 the completion
  block (`[dev+0x2A10]`: +0 the last completed fence, +4 the ring position) is written, the fence once the render
  thread has read the earlier work. CBlocker_Check 826E0250 waits for the render thread instead of counting to the
  hang handler: `src/ring_wait_hook.cpp` hands over to the layer with this renderer chosen.
- **Tiling**: BeginTiling 826F19A8 / EndTiling 826F1F08: the scene drawn once at full size, EndTiling's resolves
  queued. Carbon's deferred tiling blocks (read 2026-12-21): with dev+0x2A3C & 2 the draws put their DRAW_INDX in
  lists at dev+0x32A0 (grown by 826DAA40; also 0x32B4, 0x32C8, 0x32DC) instead of the ring; EndTiling and 827063D0
  hand them to a worker thread through the interrupt callback 82706208 (it stores its parameter at dev+0x2A98 and
  sets the event at dev+0x2BE0 + 0x38 * dev+0x2BBC). Nobody runs that callback with this renderer (the scene is
  drawn once), so the worker is never woken. Checked on the console (2026-12-21): 827063D0 also raises the blocks in
  flight, dev+0x2A78 (826DB9C8 with r7 = 1), which only that worker lowers, and BlockUntilIdle 826DC188 spins while
  it is not zero: the first boot stopped after one frame with the game's thread at 100 % there (stack profile,
  sub_826DBFC0 in the collector's edition). As Most Wanted's 825AAC08, the layer leaves the count as it was
  (`carbon_d3d_draw.cpp`, hook at 827063D0).
- **Draws, clears and resolves in code** (`carbon_d3d_draw.cpp`): DrawIndexedVertices, DrawVertices, BeginVertices,
  ClearF (Carbon's Resolve clears by itself, it does not call ClearF, so every ClearF is queued), Resolve,
  BeginTiling and EndTiling, with the arguments read in each function (the same as Most Wanted's).
- **Clears and resolves**: ClearF 826F3EB0, Resolve 826F4860 queued.
- **Present**: Swap 826E3A28 runs (counts, fences, VdSwap's packets) and the frame goes to the render thread;
  InsertCallback 826DC320: callbacks run when the render thread gets there, except EndTiling's worker 82706208.
- **Presentation interval** (read 2026-12-21): SyncToPresentationInterval 826E3510 writes an interrupt (826DBF18,
  called at 826E3634) whose callback 826E3378 gets one parameter: bits 0-7 a scan-line threshold
  (`dev+0x2D34 >> 23`), bits 8-11 the vblanks to wait (interval `dev+0x33A4`: 0/1 -> 1, 2 -> 2, 4 -> 3,
  immediate -> 0), bits 12-31 a front buffer for a flip by register (the second argument; 0: the GPU's
  WAIT_REG_MEM on `[dev+0x2A14]+4` is released instead). The callback shows the frame at the first vblank at least
  that many after the last one shown (`dev+0x3F34`, against the vblank count `dev+0x3F2C` raised by the vblank
  interrupt 826E3278), at once (`dev+0x3F40` += 1, register 0x7FC86110) or queued for the vblank interrupt
  (`dev+0x3F44 + 8 i`, indices 0x3FC4/0x3FC8). Swap waits, through CBlocker_Check, while 15 frames are not shown
  (`dev+0x3F38 - dev+0x3F40`). With nobody reading the ring that callback never ran, so the layer captures its
  parameter in 826DBF18, has the game's thread wait for the vblanks (100 ms limit) and runs 826E3378 itself, as
  nfsmw-nx's layer waits for Most Wanted's. **The deko3d mode therefore still needs the vblank interrupt and the
  GPU register writes (0x7FC8xxxx) handled**, whatever the engine's startup replaces.
- **Code**: `app/src/deko3d/carbon_d3d.h` and `carbon_d3d_ring.cpp` (ring, fences, InsertCallback, wait step,
  presentation interval, Swap); listed in `hooks_usa.txt` so each edition gets them translated, but not built until
  the engine is linked (`NFSCARBON_DEKO3D_LAYER`; until then codegen only sees their addresses as hooked: the weak
  original stays). The trace no longer wraps the five addresses this file hooks.
- **Resources** (`carbon_d3d_resources.cpp`, read 2026-12-21): CreatePixelShader 826E5498 / CreateVertexShader
  826E5900 take the contiguous container (flags 0x102A11xx, bit 0 for vertex shaders; virtual part copied into the
  object at +0x28 / +0x368, physical part into physical memory): registered by the object's address with the
  container (`RegisterGuestShaderContainer`). CreateVertexDeclaration 826E5D38: object of 0x38 + 12 n, count at
  +0x18, elements at +0x34; recorded by address (`FindVertexDeclarationLocked`, defined there). The inner unlock
  826DD0B8 (resource, base data, mip data; D3DTexture_UnlockRect 826E2F90 jumps to it with the texture): the
  texture's ranges noted and `MarkTextureUnlockedLocked` queued. D3DResource_Destroy 826DCCB8: the host side
  released behind the work that uses it.

Open: whether Carbon's D3D records command buffers (the device has the field, 0x3354; 826F7060 sets it).

## Linking the renderer in (2026-12-21)

`DEKO3D=on` (Switch) now links the engine and the layer into the NRO (`app/cmake/deko3d_engine.cmake`):

- **Choice**: `nfscarbon_renderer = "deko3d"` (`src/nfscarbon_switch.cpp`, read once at boot; in a build without the
  renderer it falls back to `"carbon"` with a warning). Default `"carbon"`: nothing changes.
- **The guest's GPU without drawing**: the native renderer's graphics system in a guest-only mode
  (`renderer/src/gpu_system.cpp`, `CreateGpuSystem(true)`): no Vulkan device, presenter or command processor; the MMIO
  registers (written values read back) and the vblank thread with its interrupt (the presentation callback needs
  them; same rate setting as now, `carbon_gpu_vsync`). The SDK's `ReXApp::SetupPresentation` now takes a graphics
  system without a presenter as the app presenting by itself (as nfsmw-nx's SDK).
- **Start and stop** (`src/nfscarbon_app.h`, `src/deko3d/carbon_d3d_app.cpp`): the engine's drawer for the SDK's
  menus, `StartRenderer` before the game starts, the window size, `ShutdownRenderer`. Direct3D_CreateDevice 826E0328
  tells the engine the guest's device (`Video::SetGuestDevice`).
- **What the engine expects of its app** (`src/deko3d/carbon_d3d_compat.cpp`): the banjo/masseffect keys it reads
  (nfsmw-nx's values), empty profiler hooks, the base's occlusion and touch-slot pieces, an empty built-in shader
  cache (game shaders come from the installer's package later), and SDK functions this SDK lacks (address waits;
  no system core). Found by compiling every engine and layer source to objects and listing the symbols none of them
  defines (scratch census; what remains is the SDK, libc, libnx and plume).
- **SDK additions**: `rex/banjo_switch_default.h`, `rex/sys_counters.h` (RexSwitchPerfAdd only),
  `RexSwitchSetCurrentThreadCoresWithSystem`, `RexSwitchProcessCoreMask`, `RexSwitchSystemCore` (-1),
  `RexSwitchUnpinCurrentThread`, `RexSwitchSystemCoreDescribe`.
- **Not verified yet**: the real toolchain's build (only the scratch aarch64 check here), and o1heap's header
  (`guest_records.cpp`), which only the build machine has.

## Game shaders (2026-12-21)

The first boot that ran (menus and a race, by ear) drew nothing of the game: every draw "no host shader". The game's
shaders come from its own containers, made on the PC by `tools/deko3d_game_shaders.sh <folder of containers>`
(nfsmw-nx's chain): XenosRecomp (`tools/xenos_recomp/`, Clang) -> SPIR-V -> SPIRV-Cross -> `deko3d_glsl.py` -> uam
check -> `deko3d_glsl_opt.py` -> `deko3d_glsl.bin` (beside the NRO; the shader table was built into the NRO then). Game data:
`out/` only, never committed. Tried here on the 79 containers the console captured in that run: 78 translated, and all
78 compiled with uam (vs median 2.8 KB of DKSH, ps 5.4 KB, the largest 89.5 KB). The one left, vertex shader
B620001712A55EB1, reads POSITION5 and POSITION6, inputs Renut's vertex input locations do not place ("partial explicit
stage input location assignment"); solved with the next section.

## Every shader from the game's files (2026-12-24)

Until now the shaders were the ones a console captured while playing. `tools/find_shaders.cpp` (run by
`tools/deko3d_game_shaders.sh`) takes the containers out of the files themselves: by their header, in every file, in the JDLZ blocks
inside them, and in the image of default.xex.

**On collector_usa** (the player's run): 84 shaders, 31 vertex and 53 pixel: 81 in `NFS/ZZDATA0.BIN`, 3 in
default.xex. The 81 the renderer used are all among them. The game makes 82, all within ten seconds of its start (the
sessions with an empty table logged 82, and hours of sessions since never another), so nothing waits to be met in some later
scene. The 48,120 HUFF / COMP / RAWW blocks the tool does not open cannot hold one the game uses: every one of the 82 was found
without them.

- **B620001712A55EB1** translates: its POSITION5 and 6 take locations 23 and 24, those of BLENDWEIGHT1-3, COLOR2 and NORMAL1, which
  none of the 78 others reads (`RENUT_VERTEX_INPUTS_MORPH`, for the translator and the engine alike). The other 78 captured
  shaders come out as the same GLSL, byte for byte, so the consoles' compiled variants stay good.
- **The NRO holds nothing of the game**: `deko3d_glsl.bin` is version 2, the shader table in it (the form the engine reads from
  the installers of the other ports), and the table built into the NRO is gone. The engine's own reader, run on the PC: 79
  shaders, no difference to the table and texts it was made from.
- **The first start** (`PrepareProgress` in `render/pipeline.h`): with an empty `deko3d_shaders.bin`, or one made with another
  package or release list (`shaders_ready.txt`), the basic variant of every shader and then every listed pipeline are built
  before the game goes on from its Direct3D_CreateDevice, the CPU at the system's loading speed, behind a window
  (`app/src/menu/prepare_window.cpp`). Before, a new console compiled its variants while playing, at a tenth of a core. The list
  is the console's own `pipeline_list.bin` and the release's `pipeline_seed.bin`. If nothing finishes for 45 s the game goes on
  and the rest is compiled as before. `nfscarbon_prepare_shaders = false` turns it off. **The window has not been seen on the
  console yet.**
- **What it is for, measured** (the player, 2026-12-24, cd0eb0e): the first start on an emptied SD card, without a list and so
  without the window (the basic variants were not prepared then): 254 variants compiled in 48 minutes of play, 386 ms each on
  average; for 60 of them a draw waited, 16.6 s in all. The longest frames: 1.6 s at the start, 2.1 s two minutes in, 1.6 s in a
  race, 3.9 s later. The package with the shader table in it worked: 84 shaders, none missing.

- **All nine editions have the same 84 shaders** (the player's run of `FIND_ONLY=1` on the eight others, 2026-12-24): in each, 81
  in `ZZDATA0.BIN` and 3 in the image, 84 in all, and all 84 of collector_usa's among them. They are compared by the XXH3 of the
  container, which is also what the renderer looks a shader up by. So one `pipeline_seed.bin` serves every edition, a
  `deko3d_glsl.bin` made from one works with the others, and what the renderer does for one shader by its hash holds in all.
  Read from the files: no other edition has been played with this renderer yet.

- **Played with it** (the player's career to the first boss, 2026-12-24 / 25, collector_usa, Horizon OC installed): the
  preparation did 396 of 396 in 2.6 s, 23 variants compiled (a console with a cache already; a start from nothing not yet seen). After
  it no draw waited for a compile in 106 minutes, and the console did not go down (76 minutes in one piece; it had, earlier, with the
  port's four clock sessions).
- **The list**: 312 pipelines -> 475. 76 minutes of career at 720p added 4, SMAA, motion blur and 8x anisotropy included; the
  other 159 came once the resolution was set to 648. 146 of them are pipelines the list had, without bit 31 of `fetch_pad` (constant
  926: "everything at 1x", `SasrtPlainFetchMask`), which only a 720-line picture has. So a list from 720p alone leaves every other
  resolution to compile while playing: 83 variants in 12 minutes here, in the background, no draw waiting. **For the
  release's list**: 29 of its 1x pipelines have no such twin, and 8 of the others no 1x one: `tools/pipeline_seed.py` adds them.
- **The list is about done**: a last hour with Autosculpt, vinyls, split screen, races in the other bosses' districts and every
  setting tried added 16 (475 -> 491), none with a pair of shaders not met before. With the twins 529.

- **The installer page makes the package too** (2026-12-25, `installer/`, published with v2.0.0): the same search
  (`tools/shader_containers.h`), XenosRecomp, DXC v1.8.2407 and SPIRV-Cross as WebAssembly, and the two Python tools as they are.
  With the 79 captured containers, against the package the PC chain makes of them: every GLSL, constant and table number the
  same (`installer/test/chain.mjs`). In Chromium on two slow cores, on a made-up disc (default.xex encrypted and packed, the
  rest raw and in JDLZ blocks): 41 s for the update package. Its file is 1.4 MB, not compressed; the program unpacks it the same
  way (checked on the PC with zstd's own code).
- **With the real discs** (the player, the same day): collector_usa's folder gives the same 84 shaders as his PC's package,
  nothing different; collector_pal's full package made in Firefox in 42 s (5.0 GB). On the console, from an empty folder and the
  forwarder: the package read (84 shaders), 613 of 613 prepared in 45.6 s, no compile after it, no error; 7.6-9.0 us a draw and
  28.3-30 fps in the race (4,064 draws at 28.8). Not tried: choosing an `.iso` in the new page.

## Frame generation (2026-12-25)

Asked for in issue 7. The engine carried it already (blacklight_reswitch's generator over lsfg-deko3d, `backend/lsfg_present.cpp`);
its library and three ends were missing: `app/thirdparty/lsfg-deko3d`, `RENUT_LSFG` in `cmake/deko3d_engine.cmake`, the rate it asks of
the game (`g_renut_lsfg_hold_fps`, taken by `LimitFrameRate`), and the menu's two rows. Off by default; off, the present is as before.
Status Monitor's number counts the generated frames, `rex_perfil.log` the game's own.

- **On the console** (the player, 2026-12-25, stock clocks, 30 x2, 720p): 60.0 shown from 30.0 real, the images 18 and 15.4 ms
  apart. Its GPU a real frame: Performance 4.2 ms for the chain and 0.9-1.2 for the two copies, Quality 7.2 and 1.2. In crowded
  races (2,300-2,900 draws, GPU at 97-99 %) 28-30 real and 57-60 shown with Performance, 26-29 and 52-59 with Quality.
- **What it spoils**: the race's panel at the top right (names, times, places) and the target marks are drawn over a moving
  picture and come out doubled in the generated frames; the player finds it not a good match for Carbon and keeps it as an
  experiment. The way out would be to generate from the picture before the HUD (the engine knows where that is, `banjo_renut_smaa_after_ps`)
  and lay the HUD over both frames: a pass and a copy more, not begun.
- Status Monitor showed 30 all the same: it works its number out of the times between frames, which only the real ones wrote.
  Corrected after that session.
- **The room there was**, worked out before: the generator's authors measured 5.1 ms of GPU a real frame (Beautiful Katamari,
  handheld 720p, the light network). Carbon at stock clocks, windows of 10 s with over 1,500 draws a frame (the career of 2026-12-25): GPU
  24.6 ms at 720p without anti-aliasing (8.7 left of 33.3), 27.4 with SMAA, motion blur and 8x anisotropy (5.9 left), 30.3 in
  the crowded ones over 3,000 draws (3 left), 24.1 at 648 lines without anti-aliasing (9.2 left). So it may fit with
  anti-aliasing off, and not in the crowds.
- **To read in the log**: "[lsfg] ready", "[lsfg pace]" (frames shown a second, the interval before each), and with
  `renut_lsfg_profile = 10` "[lsfg gpu]" (its cost in ms).

## The other editions (2026-12-25)

- **The shaders and the pipeline list** are the same in all nine (above).
- **The CPU side**: arguments in registers, r14-r31 as locals and the hot functions together were collector_usa's alone.
  `tools/carry_speedups.py` takes them to the others from the images codegen writes: 165 `share_registers` marks and 2,236
  function names, found by their instructions in the order the functions have. tools/codegen.sh runs
  `tools/args_in_registers` for every edition with `non_volatile_as_local` on, and stops (exit code 3) at a function that needs a
  mark and has none; `--registers` adds it. On the real images: 165 of 165 marks in all eight, 2,236 (usa) or 2,221 of the
  2,236 names; USA's codegen found no function without its mark.
- **USA on the console** (2026-12-25, from an empty folder, PGO off): the preparation window came, 613 of 613 pipelines in
  46.2 s, and not one compile after it, also at 540 and 612 lines. No errors. About 30 fps; a crowded race start of about 3,400
  draws at 23.6, the render thread at 12.1 us a draw (collector_usa with PGO: about 8.9).
- **PGO**: `tools/carry_profile.py` makes an edition's profile out of collector_usa's. GCC finds a function's counts by a
  CRC of its name and takes them when the checksum of its flow is the same; the tool pairs the functions of the two images and
  writes the counts under the other names and files. The renderer's files are the same sources and are copied. Tried on the PC:
  three real generated files with their addresses moved and put into other files, all 1,369 functions with an invented profile
  got their own counts and none was refused; 72,000 functions of an invented image, none paired wrongly. The hooks' functions
  that only their own file sees are left without a profile. On the real images: 72,182 of USA's 72,222 functions paired.
- **USA with the carried profile on the console** (2026-12-25, 720p, default settings): 8.1-9.1 us a draw in the heavy stretches
  (12.1 without); 3,000-3,470 draws a frame held 29.5-30.0 fps, where the crowded race start had been at 23.6. The slowest
  frames of those starts are still 60-111 ms (1 % low 12.5-19). No compile, no error in a session of four minutes.
- `tools/all_regions.sh` does all of it for each edition: codegen, the marks, the profile, the build.
- **The other seven on the console** (2026-12-25, one or two races each, 720p, default settings, empty shader cache): pal2, pal,
  fr, it, de, es and collector_pal all start, make a profile, play their own language's videos (each checked against the
  game's decoder) and race. Preparation 46.2-51.3 s, no compile after it, no error or crash. 7.8-9.5 us a draw; 3,000-3,500
  draws a frame at 28.9-30 fps. Race Wars (collector_pal, 4,340 draws) 27.9. Subtitles show in pal with a language other
  than English (the player's word). Not tried: the career further on. collector_usa built again the same day: 28.9 fps at 4,111
  draws, no error.
- fr, it, de and es look for four subtitle files (EA_Bumper_WS, EAHD_Bumper, INTRO19NG, INTRO20COUNTDOWN) that are not found;
  the Italian disc does not have them.
- **Open, small**: at crowded race starts the sound misses its time for 20-130 ms, in every edition (the log's `hueco` lines
  one after another, up to 6): the mixer falls behind the queue of 85 ms. The player did not hear it.
  `audio_switch_tramas_en_cola = 24` makes the queue 128 ms at the price of later sound (not tried).
- pal2 and fr first failed to build ("profile data for function N is corrupted"): a function of the source without a pair has
  the address, so the name, of another function of the target, and its record had been copied beside that one's own (GCC wants
  one record of a number in a file). `tools/carry_profile.py` leaves such records out now (made again on the PC and built).

## Split screen on one console (2026-12-25)

A Switch Lite's own buttons and the first controller were both player 1, so split screen could not be started with them.
`input_console_own_player` (menu, off) makes them players 1 and 2. The player raced so at 30 fps, 1,000-1,500 draws a frame.
**Open**: after it, starting the career in the same run ended in the game's bare PAUSE screen (no menu on it); a restart cured
it, and the career started with the setting still on. The player had switched the second controller off in between, so the game
is most likely waiting for it (not tried: switching it on again at that screen). The log now says when a player's controller
comes and goes.

## The default renderer goes (2026-12-21)

The player's decision: the deko3d renderer replaces the default (Vulkan/NVK) renderer entirely; there will not be two.
The default renderer stays only as the fallback until deko3d passes the checklist (races drawn correctly, at least its
frame rate); then it is removed with Mesa/NVK, and the video menu's rows are the deko3d renderer's alone.

## First picture (2026-12-21)

With the 81 captured shaders (deko3d_glsl.bin beside the NRO) the menus, loading screens, the garage and the race start
drew correctly (the player's videos). Open:
- **FPS Limit**: the video menu's carbon_gpu_fps_cap is the default renderer's (renderer.cpp); in this mode the
  guest-only system's vblank is 1 kHz and nothing held the game: the menus ran at 54-60 at "30". The layer now holds the
  game thread at Swap as renderer.cpp does (`LimitFrameRate`, counted as the frame limiter's wait). The menu's other
  renderer rows (anisotropy, resolution, mirror at half rate) are still the default renderer's only.
- **Race geometry**: right at the countdown, then within seconds stretched, spiky polygons, the player's car torn, the
  road mostly untextured grey. Cause not known yet.
- **Second run (FPS Limit fixed)**: 30/40/60 hold; the menu reaches 56 at 60 (the default renderer: 27 at stock
  clocks); no audio gaps even at 9 fps. Race: about 4,000 draws a frame (menus about 430), the render thread 92-114 ms a
  frame, the GPU 23-26 ms. Its stack profile: FastDrawLocked's own time 20 %, mutex waits 15 % (KickLocked's mutex,
  about 16 kicks a frame, and malloc's lock), vertex and index hashing about 14 %, textures 8 %. Of 367,000 draws in
  10 s, 211,000 take the range path because their index buffer was seen rewritten ("index dynamic"); 325 stale copies
  caught. The corruption comes with movement and stops when the car stops: rewritten geometry drawn from an old copy
  is the first suspect; a run with the verify switches (fast draw, device deltas, whole buffers, store cards, fetch
  cache, chain reuse) is to tell which part.
- **Verify run (2026-12-21)**: every verify that reported found 0 differences (device deltas, about 120,000 draws in
  10 s; clip planes, spec keys, mesh binds, texture slots, fetch). The corruption was still there with the fast draw
  verify on (which draws with the derived values), also in the in-engine pre-race camera sequence: the camera's
  movement, not only the car's. So not the fast path or the device deltas; the vertex and index data is next (85 % of
  race draws have an index buffer marked rewritten). The verify switches themselves are not usable on Carbon:
  snapshot_deltas_verify threw std::bad_alloc in CapturePool::Take on the loading screen with 1.8 GB of heap free (a
  wrong size), and with store_cards_verify the render thread's frame grew from 83 to 238 ms in 70 s.
- **Fresh geometry test**: `nfscarbon_deko3d_fresh_geometry = true` (renut draw.cpp) makes every indexed draw read
  its indices from guest memory and every vertex range convert from guest memory: no index or stream cache entry and no
  copy queued earlier in the kick. Run with `banjo_renut_whole_buffers = false` and `banjo_renut_mesh_objects = false`
  so no other kept copy is drawn. If the torn geometry goes, a kept copy was stale.
  **Result (2026-12-22): no change with it on**, so no kept copy of indices or vertices is the cause.
- **Depth clears (2026-12-22): right for the console, not the cause of the torn picture.** Taken first for its cause;
  the next run had both changes and the same picture, and its `[deko3d_frame]` lines show the scene's depth cleared whole
  at the start of every frame. Kept, as they are what the EDRAM does:
  - BeginTiling 826F19A8 clears one tile's size only; the other tiles are cleared by the resolve of the tile before
    (EndTiling 826F1F08 adds 0x100 and 0x200 itself). The hook clears the whole scene there.
  - 82505C00 lays each view's surfaces out from EDRAM tile 0, the depth after the colours. The log confirms it: 40061760
    (1280x736) at tile 1312 and 40061960 (1280x720) at 1328, Most Wanted's own numbers; DepthRowAliasesLocked is built
    for Carbon too (`nfscarbon_deko3d_depth_aliases`).
  - `[deko3d_frame]`: three race frames' passes, taken by themselves. A race's scene is one tile of 1280x720 with
    2,700 draws and 218,000 triangles; the start sequence's is two of 1280x368 at 2x MSAA.
- **The torn picture was wrong index lists; fixed (2026-12-22, confirmed on the console)**. Two consecutive frames of
  the start sequence: the small meshes of a car whole, the large ones with corners joined wrongly and many corners on
  the car's origin (an index past the mesh's vertices reads zeros), the frame after perfect. Each indexed draw's indices
  are now copied at the call (`nfscarbon_deko3d_copy_indices`, on; carbon_d3d_draw.cpp, IndicesAtTheCall) and races are
  right. **Why is not proven.** The first explanation, lists rewritten by the game before the render thread read them,
  was wrong: 0 of 3.2 million lists and 0 of 400,000 sampled vertex ranges had changed. What is left is where the list
  is looked for: the Xbox 360's GPU takes the address from the draw's packet, written at the call; the engine reads the
  index buffer's header up to a frame later. That does happen: of the headers looked at in a race (one draw in
  sixteen), 45 of 20,552 in one 10 s stretch, all within one moment, pointed at another list by the time of their draw,
  and none in the other stretches. So rare a case explains bursts, not all that was seen; the copy stays.
- **Race speed (first run)**: 6-12 fps; the render thread 85-156 ms a frame against the GPU's 22-25 ms; the first run
  also made 135 uam compiles (49 a draw waited for, 13.6 s), which the DKSH cache keeps for the next run.
- **Race speed (2026-12-22, stock clocks, 720p)**: 10 to 25 fps, about 2,300 draws a frame; the render thread is the
  limit (66 ms a frame in one stretch of 14.8 fps, about 28 us a draw), the GPU at 24 ms is within a 30 fps frame. From
  the stack profile (taken before the index copy) and that run's log:
  - 9.5 % of the render thread waited for the ring cleaner's lock at the kicks (Video::KickLocked). The cleaner shared
    core 2 with the audio mixer, which has the higher priority and takes 30-70 % of it: `nfscarbon_deko3d_cleaner_core`
    (0) moves it. Another 5 % waited for the C library's allocator lock.
  - The engine's fast geometry paths (whole buffers, mesh objects) need the **store cards** (tools/store_cards.py in
    renut_nx_ultimate_base: the recompiled code marks each page it writes); without them every stream is hashed again
    each kick (835 MB in 10 s) and nothing is drawn whole. The largest step still open on the CPU side.
  - `RENUT_DIAG_CENSUS_OFF`, inline atomics and `-mearly-ra=none` as nfsmw-nx builds the same engine; the interval memo
    skipped as there (it answered 0 checks of 172,586); the bloom chain in the game's own formats.
  - The 2D pass at the end of a race frame is 493 draws for 1,608 triangles.

- **After it (2026-12-22, the next console run; races of 2,200 to 4,300 draws a frame)**: 18.4 us a draw against 22.5 (the
  medians of each run's race stretches); the wait for the cleaner's lock is gone. 10 to 26 fps: these races had more
  draws a frame. Now three threads are near a whole core each: the render thread, Main XThread (the game's draws) and
  the preparer (XThread). Found in it and changed:
  - **The audio decoder took the render thread's core.** In the stretches of 10-11 fps the render thread had work for
    82-84 % of the time and ran for about 63 %; in a stretch with little sound the two agree within 2 %. The XMA decoder
    (0x2B, any core) used about 36 % of a core there. `audio_threads_avoid_core` (1 with this renderer) keeps it and the
    Audio Worker off that core. Inferred from the two numbers, not seen directly.
  - **Constants copied into the unread ring** by each draw of the game: `nfscarbon_deko3d_skip_ring_copies`
    (carbon_d3d_draw.cpp, SkipRingCopies), checked with the console build's own code in an emulator.

- **After that (2026-12-22, third console run)**: 16.1 us a draw, 4.2 kicks a frame (8.3 before). 28.5-29.4 fps at
  1,400-1,600 draws a frame, 11.7-14 at 3,500-3,960; the GPU 22-26 ms. **The render thread is no longer the limit**: it
  waits for work 38 % of the time, about 55 ms of work in an 85 ms frame in the heaviest stretch. What is left is the
  game's own code: the preparer uses about 93 % of core 0, all threads 345-360 % of four cores, and the profile is flat
  (no function over 3 %). So the store cards are no longer next.
  - **Sound** suffers in the same stretches. The mixer reaches 85-88 % of its core, the XMA decoder 36 % of one, and
    `audio_threads_avoid_core` made it worse in part: the decoder could land on core 2 under the mixer. Now off that core
    too (audio_system.cpp).
  - **XMA frame cache** (sdk/src/audio/xma_frame_cache.h, from nfsmw-nx): a frame met before after the same previous frame
    is not decoded again. `audio_xma_cache`, `audio_xma_cache_mb` (192), `audio_xma_cache_verify`. The `[xma] frame cache:`
    line every 10 s says how much it answers.
  - **The recompiled code's registers** (collector_usa; boots and races, 2026-12-22). In the preparer's and the main
    thread's hot functions about 19 % of the instructions move the guest's registers to and from memory, 5-6 % of them
    r14-r31: `non_volatile_as_local` is on now. It needed 159 functions marked `share_registers` (pieces that take these
    registers from the function that jumps to them; `tools/register_probe.sh` lists them without touching app/). Three
    more than the scan finds only pass them on, two load the video decoder's constants, and one is the audio server's
    wait, whose hook reads its caller's r31. Checked: every call site of a marked function has the registers written, no
    marked function uses the save helpers, and the scan finds none in the code as it will be generated (simulated).
    tools/codegen.sh runs the scan every time and stops if one is missing. The marks of functions the manifest declares
    are in the manifest: its entries replace the overrides'.
  - `non_argument_as_local` (r0, r2, r11, r12, f0, v32-v63) stays off: 2.5-3 % more, but over 40 functions read one of
    them after a call.
  - The PGO profile does not fit code generated anew. It is recorded again when the generator's options and passes are
    done, with the renderer and plume in it; until then builds are `PGO=off`.

- **With the frame cache and the new core mask (2026-12-22, fourth console run, before the register change)**: a frame
  takes 20.4-20.9 ms per 1,000 draws against 21.1-23.0 in the run before (stretches of 1,600 to 4,100 draws a frame):
  13.1 fps against 12.3 in the heaviest. The render thread's cost a draw is the same (15.7 us, the medians).
  - **Sound**: 13 missing blocks in the whole session against 60, 9 of them in one stretch, none in most of the race. The
    cache answers 80 % in the first 10 s of a race and 97-99 % later (15,500 frames, 21 MB); 0 differences in the 3,300
    answers checked. A context costs 22-27 us (about 92 before), its data is ready in about 54 us (about 370).
  - The XMA decoder still used 10-20 % of a core: it finished before the next kick, so it was woken 22,000-32,000 times
    in 10 s, and swept all 320 contexts before each sleep. Now the kicking thread finishes a context the cache answered
    last time (`audio_xma_cached_inline`), and the sweep runs at most every 5 ms (`audio_xma_sweep_ms`). Not run yet.
  - **The limit now, as far as the figures go**: Main XThread, which executes the frame's list, runs about 63 % of the
    time in the heaviest stretches and waits about 7 %. The rest it seems to be ready without a core. The preparer waits
    10-14 ms a frame for it. `cores idle` in rex_perfil.log (new) will show whether a core was free.

- **Registers as locals, cached sound in the kicking thread, no PGO (2026-12-22, fifth console run)**: 18.9-20.0 ms a
  1,000 draws in stretches of 1,600 to 4,100 draws (20.4-20.9 before, with PGO): 14.4 fps at 3,700 draws, 28.4 at 1,770. A
  race sits near 30 except where the draws are many. The XMA decoder uses next to nothing (0-3,000 contexts in 10 s
  against 40,000). **The player's decision: builds stay without PGO until this limit is dealt with**, then it is weighed.
  - **What limits the heavy stretches** (stack samples of the eight 10 s stretches at 14-21 fps, about 58 ms a frame):
    - The **executor** (Main XThread) is busy with its list for 98 % of the frame: it runs 64 %, waits for commands 8 %,
      and for about 23 % it is ready without a core. 23 % of its time is the renderer's draw capture (QueueDraw).
    - The **preparer**: 48 % simulation, 36 % building the list, 10 % waiting for the executor. It has core 0 to itself,
      which is idle 2-5 %.
    - The **simulation takes 40-47 % of the time at 14 fps and at 30 alike**: it runs fixed steps of 1/60 s, up to 8 a
      frame (sub_82529BE0 collector). A longer frame has more steps, which make it longer still; every millisecond saved
      elsewhere comes back larger. The step is not changed: it is the game's handling.
  - Next: LTO for the renderer and plume (`NFSCARBON_DEKO3D_LTO`), and the executor placed in two ways that take turns
    every 2 s. `cores idle` in rex_perfil.log gives all four cores (it gave core 0 alone in this run).

- **LTO for the renderer, the executor's placement compared (2026-12-22, sixth console run, commit 899c19e, no PGO)**, by
  draws a frame: over 3,400, 14.8 fps (14.4 before); 2,400-2,900, 19.7 (19.4); 2,000-2,400, 24.3 (21.9); 1,600-2,000,
  28.6 (28.4). The render thread: 15.3 us a draw (15.6).
  - **The executor at 0x2B on every core but the preparer's won in every report**: 65.85 -> 62.49 ms a frame in the most
    crowded race, 52.98 -> 51.97 ms over all frames above 36 ms. It is the default now (`nfscarbon_executor_priority`)
    and the comparison is removed.
  - **All four cores are busy in the heaviest stretches**: idle 4-9 %, 3-5 %, 1-2 % and 10-12 % (cores 0-3). Moving
    threads around has little left to give; the work itself has to get smaller. The game's process uses 326-333 % of 400,
    and 45-50 % of a core goes to something outside it all the time, menus included (system modules, overlays).
  - **60 sound blocks missing** (28 in the run before), nearly all in a race's first 50 s, where the audio mixer uses
    84-91 % of its core. By the phase of the turns about 40 fell in the old placement and 17 in the new one.
  - Next (run in the seventh, below):
    - r0, r11 and r12 are C++ locals too (`scratch_as_local`, a new option of the code generator, collector_usa only). Six
      more functions take them from their caller and are marked; tools/codegen.sh scans for others. The estimate is
      2-2.5 % of the instructions the game runs most. `rexglue` has to be built again for it.
    - The guest clock is read without a mutex (sdk/src/core/clock.cpp): 4 % of the mixer's time, asked once per voice.
    - The volume ramp sub_826D1678 is native (6 % of the mixer's time). On the PC: 400,000 blocks, every bit the same as
      the recompiled function's.
  - Tried on the generated code and dropped: nfsmw-nx's pass that removes dead writes to the context. About 2,100 writes
    in all of the game.

- **Scratch registers as locals, native ramp, lock-free clock, the executor off the preparer's core (2026-12-22, seventh
  console run, commit d77941f, no PGO)**, with Status Monitor and four system modules (MissionControl, sys-con, emuiibo,
  ldn_mitm) off: over 3,400 draws 17.3 fps (14.8 before), 2,400-2,900 23.7 (19.7), 2,000-2,400 27.5 (24.3), under 2,000
  29-30. The two causes are not separated; what runs outside the game went from 48-53 % of a core to 35-42 %.
  - 7 missing requests in the mixer, 10 silent blocks (227 and 60 before); 3 of the 10 in the menus.
  - **The render thread is the limit from 2,000 to 3,400 draws now**: 39.4 of the frame's 42.4 ms at 2,600 draws (15.2 us
    a draw, as before). Its own time is spread (stack samples of an earlier build): FastDrawLocked 25 %, the content
    hashes 12 %, PrepareGeometry 7 %, DeviceForDraw 6 %, FillTextures 5 %. Core 1 is idle 2-10 %.
  - **The renderer's report made a stutter every 10 s**: it holds the game's thread for 38-61 ms and is in the longest
    frame of nearly every 10 s (75-110 ms, also where the race runs at 30). Most of it is waiting for the SD, once for
    each KB of newlib's stdio buffer. The log file has a buffer of 128 KB now, and warnings no longer flush it (not run
    yet).
  - The PGO options include the renderer and plume now (`PGO=generate` / `use`); nothing changes with `PGO=off`.

- **Arguments in registers (2026-12-22)**. In the hot code of the preparer and the executor
  (stack samples, 16 instructions around each) 16 % of the instructions stored guest registers in PPCContext or read them
  back; most of the stores nobody read (r3-r11, f0-f13 at the end of a function).
  - `tools/args_in_registers/`: the pass of nfsmw-nx's code generator (off there), as a step of tools/codegen.sh after the
    hooks' addresses are known. Direct calls pass r3-r10, f1-f13, lr and the scratch registers as C++ arguments and return
    r3; a data flow over the whole game says which. 109,000 calls converted, 24,500 (indirect, imports, hooked functions)
    keep the old convention. Editions: collector_usa. `ARGS_IN_REGISTERS=off bash tools/codegen.sh` leaves it out. It
    makes `scratch_as_local` unnecessary.
  - On ARM64 (clang, 14 files with 39 % of the samples), weighted by the samples: 6 % fewer instructions, 24 % fewer
    memory accesses, 40 % fewer stores.
  - Checked on the PC: all 72,457 functions compiled in both forms and run on the same random memory and registers, twice.
    Compared: every byte of the 4 GB, the arguments of 2 million calls to unknown code (imports, indirect calls), r1, r3,
    f1, the vector registers. The same but for 18 runs: which of two NaNs an operation keeps, and one leftover f1 of 2^-147
    that the compiler converted on the other side of a flush-to-zero switch.
  - It trusts the calling convention in one point: what a function leaves in r4-r10 / f2-f13 is not an argument of the next
    unknown call. All 24,517 of those calls were scanned for one (a leftover below an argument written for the call): none;
    the gaps are the slots of float arguments and registers used to load a virtual function's address.
  - A hook added after the last codegen would never be called (the callers go straight to the function): tools/build.sh
    compares the list of hooked functions and stops.
- **The hot functions together, for this edition** (`app/function_order_collector_usa.ld`, from the console's stack samples).
  Until now this edition was linked with the USA file, whose names are other functions here.

- **Arguments in registers, function order, the log's buffer (2026-12-22, eighth console run, commit 0c40313, no PGO)**: the
  game runs a whole race as before. Frame time per 1,000 draws 15.0 ms (16.2 before) over 2,400 draws: 18.4 fps at 3,630
  draws (17.3), 26.2 at 2,540 (23.7), 29.9 at 1,760 (29.0).
  - The preparer went from 88-92 % of its core to 72-82 %. **The render thread alone is the limit now**: 96-98 % of core 1
    (idle 1-2 %), 37.5 of the 38.4 ms at 2,540 draws, 15.5 us a draw. The other cores are idle 8-20 %, 2-18 % and 8-32 %.
  - The stutter every 10 s is gone: the report holds the game's thread for 1-5 ms (38-61 before), and where the race runs
    at 30 the longest frame of each 10 s is 35-65 ms (74-84 before), the 1 % low mostly 23-29 fps (16-18 before).
  - 60 silent blocks again (10 in the run before): the race's start played a fifth more sound (239,000 bus mixes in its
    first 10 s against 200,000) and the mixer's core was full. In its samples 2 % went to opening codecs (500 in 10 s, 0.4 ms
    each) and as much to clearing buffers. Now opened codecs are kept and put back to their first state
    (`XmaCodec`, sdk/src/audio/xma_context.cpp; on the PC 72,000 frames the same as from a new codec) and only what is read
    is cleared. Not run yet.

- **PGO recording (2026-12-22, commit 3fbf935, `PGO=generate`, collector_usa)**: 82 minutes with one 9 minute gap (the
  console most likely slept), 21 dumps, no crash: career races, free roam, menus. The instrumented build runs the races
  at 10-30 fps; each dump takes 10-35 s.
- **PGO and the kept XMA codecs (2026-12-22, ninth console run, commit 3fbf935, `PGO=use`)**: the same race twice, stock
  clocks, no crash, no new kind of warning. Both changes are new since the eighth run, so the gain is of the two together.

  | draws a frame | fps, eighth run | fps, this run | render thread, ms (eighth -> this) |
  |---|---|---|---|
  | 3,400 and more | 18.4 | 22.1 | 53.3 -> 38.3 |
  | 2,900-3,400 | 21.1 | 24.7 | 46.3 -> 35.1 |
  | 2,400-2,900 | 26.2 | 28.3 | 37.5 -> 30.0 |
  | 2,000-2,400 | 27.1 | 30.0 | 36.3 -> 25.6 |
  | 1,600-2,000 | 29.9 | 29.9 | 27.6 -> 21.4 |

  - The render thread went from 15.5 to 11.3 us a draw. **It is not the sole limit any more**: it is busy 38.3 of the
    45.3 ms over 3,400 draws. In the race's first 40 s all four cores are 81-97 % busy (preparer 84-90 % of core 0,
    render thread 81-92 % of core 1, executor 68-70 % and mixer 58-76 % on the two others).
  - The preparer gained little: 38-41 ms a frame at 3,660-3,950 draws (40-44 at about 3,630 before).
  - Each race is under 29 fps for its first 40 s or so and at 29-30 after that, with the slowest 1 % at 29 fps in most
    of the lighter stretches.
  - 9 silent blocks (60 before), 4 of them at the second race's start. No codec opened in the last reports, 111-119 reset
    each 10 s; 200 frames checked against FFmpeg each 10 s, none different.
  - Status Monitor was on in the second race: no difference at the same number of draws (22.9 fps at 3,535, 22.3 at 3,659).
  - To check: with a profile GCC puts hot functions in `.text.hot.<name>`, and `function_order_collector_usa.ld` only
    names `.text.<name>`, so its order probably does not apply in this build.

- **A crash with 1.7 GB free, and its cause (2026-12-22, the build of 3fbf935, `PGO=use`)**: std::bad_alloc on the executor
  thread in the first frames of a career race; the same race ran for six minutes on the next start.
  - libsysbase's `_sbrk_r` loads the heap's break, adds and stores it back with no lock, for `sbrk(0)` too. malloc's own
    calls hold malloc's lock; the renderer asks for the heap's room with `sbrk(0)` from its threads. A stale store
    between undoes malloc's growth, and malloc's next one finds the break below its last chunk's end and returns null.
  - Checked: the older console build's own `_malloc_r` and `_sbrk_r` in an emulator, with one stale store put in: null at
    62 of 64 MB free, once in 3,000 calls (none without it). On the PC, one thread growing and three asking: 700,000 of
    3 million growths found the break below; with the lock, 0. With the crashed
    build's symbols: operator new from DrawIndexedVertices' hook (826DEF20 in this edition), whose copies are at most 16 MB.
  - `_sbrk_r` in `sdk/src/ui/runtime_switch.cpp` takes the lock for every caller. nfsmw-nx has the same in
    `blur_small_alloc.cpp`, which was not ported. The bad_alloc of the verify run above (1.8 GB free) fits it as well.
  - The career race: 29-30 fps for most of six minutes, 23-27 in its crowded stretches.
- **Function order with a profile**: GCC names a hot function's section `.text.hot.<name>` with a profile. In the
  `PGO=use` build of 3fbf935, 3,669 of the 5,143 listed functions it has were in the first MB and 1,474 mostly 2-8 MB
  further. The order files and `tools/hot_functions.py` name both now. Its effect is not measured.

- **The locked break and the hot sections' order (2026-12-23, commit b83f661, `PGO=use`)**: 15 minutes, three races, no
  crash. The crash was rare, so this alone does not prove it gone.
  - The order changed nothing that shows: 22.4 fps at 3,705 draws (22.1 before), 25.4 at 3,180 (24.7), 28.6 at 2,550
    (28.3); the render thread 11.7 us a draw (11.3).
  - Up to about 2,600 draws the races hold 29-30 fps. Above it all four cores are 84-98 % busy: at 3,700 draws a frame
    takes 44.8 ms, of which render thread 38, preparer 38-40, executor 32.
  - 31 silent blocks, nearly all at the second and third race's start, where the mixer takes 72-80 % of core 2.

- **Where the crowded race starts go (2026-12-23, stack samples of the same build, six stretches at 20-26 fps)**: three
  threads share the frame almost evenly, so no single one is the limit.
  - The preparer waits 7 % of the frame for the executor's last list and is spread thin otherwise (its ten largest
    functions are 23 % of it): the simulation about half, the list the rest.
  - The executor: `MarkedDelta` 20 % of it, about 6 ms a frame, mostly the loads of its compare. Carbon's build had no map
    from Direct3D's dirty bits to the device's parts, so all 40 parts the renderer keeps were compared at every draw, for
    3.4 that changed.
  - The render thread: hashing the game's memory about 16 %. With no store cards every cached vertex and index range is
    hashed whole at its first use after each kick: 1,300 checks and 6 MB a frame, for 9-60 changes in 10 s, three times the
    cache the four cores share.
- **Changed for it (measured below)**:
  - *Carbon's dirty-bit map* (`nfscarbon_deko3d_tag_map`): a draw compares the parts whose bits were set since the last
    one, and 7 parts no bit stands for (declaration, index buffer, targets, streams, textures, viewport, shaders). Eight
    parts nothing in the renderer reads are left out. Clear, Resolve and the tilings, which send registers themselves,
    count as every bit. Every 256th draw still compares everything a draw reads; a part found changed without its bit is
    logged (`renut_marks_learn`) and compared from then on.
    Checked with the console build's own DrawIndexedVertices in an emulator: each of the bits of the three masks alone,
    six random devices each: every register it sends lies in the parts the map gives it. The four shader bits need real
    shaders and were read in the code (826FCDE8) instead.
  - *Settled ranges* (`nfscarbon_deko3d_settled_ranges`, `render/settled_range.h`): memory of a cached mesh or linear
    texture that has held still for 30 frames is read a quarter a frame, every fourth cache line in turn, and once a frame
    at most; any difference sends it back to the whole hash. **Not exact**: a write of under 320 bytes into such memory can
    show up to three frames late. Checked with 200,000 random writes: none missed, all of 319 bytes and more seen at once.

- **The dirty-bit map and the settled ranges on the console (2026-12-23, commit 678d424, `PGO=use`)**: three races in 5
  minutes, the picture right to the player, no error in the log.

  | draws a frame | fps, before | fps, this run | frame, ms |
  |---|---|---|---|
  | 3,400 and more | 22.4 | 23.9 | 44.8 -> 41.9 |
  | 2,900-3,400 | 25.4 | 25.8 | 39.5 -> 38.8 |
  | 2,400-2,900 | 28.6 (2,546 draws) | 28.4 (2,790 draws) | 35.1 -> 35.2 |

  - In the most crowded stretches the executor went from about 32 to 28 ms a frame and the preparer from 39 to 36. **The
    render thread did not change** (38 ms): reading a quarter of the lines saved less there than expected.
  - No part of the device was found changed without its bit. Of about 500,000 looks at settled ranges in 600 race frames
    none found a change (5 in the whole run, all between two races).
  - 6 silent blocks.
- **Indices in one pass, settled textures (2026-12-23, commit 585086c, `PGO=use`)**: three races, no error in the log.

  | draws a frame | b83f661 | 678d424 | 585086c |
  |---|---|---|---|
  | 3,400 and more | 22.4 fps | 23.9 | 24.8 |
  | 2,900-3,400 | 25.4 | 25.8 | 26.8 |
  | 2,400-2,900 | 28.6 (2,546 draws) | 28.4 (2,790) | 29.5 (2,627) |
  | 2,000-2,400 | 29.9 | 29.2 | 29.6 |

  The render thread went from 38.3 to 35.9 ms a frame at 3,700 draws. 10 silent blocks, 4 of them at the first race's start.
- **2 MB memory blocks (commit cd410e8)**. The guest window was never on a 2 MB boundary (`virtmemFindAslr`'s second
  argument is a guard, not an alignment), so the kernel mapped all of the game's memory with 4 KB pages, and the
  Cortex-A57's TLB (1,024 entries) covered 4 MB of it. From nfsmw-nx:
  - `switch_window_blocks`: the window lined up, memory committed 2 MB at a time. The 0xE0000000 view maps 4 KB further on
    and stays on 4 KB pages. Tried against a mock kernel with 30,000 random commits, protections and faults a run: before, no
    2 MB mapping in line; now all but that view's, no page lost or mapped twice.
  - `switch_code_blocks`, `switch_code_blocks_data`: the program's code, read-only data and data copied to where they line
    up, before anything else runs (`sdk/src/ui/switch_code_blocks.cpp`). About 100 MB more memory. Nothing may return to
    hbloader after it: every exit asks the system to close the program.
  - The log says what happened (`[window blocks]`, `[code blocks]`), and with `banjo_tlb_test_s` what the TLB costs
    (`[tlb]`): "scattered" and "grouped" are about the same where blocks are in use.
  - On the console (2026-12-23, `PGO=use`, three races, no error, the picture right to the player): the window and the code
    are on blocks. Finding a page costs nothing now in the game's memory (22.6 ns scattered and grouped) and 0-5 ns in the
    program; only the 0xE0000000 view still pays 33 ns. 522 MB of game memory in 49 chunks (511 in 229 before).

    | draws a frame | 585086c | cd410e8 | render thread, ms |
    |---|---|---|---|
    | 3,400 and more | 24.8 fps | 25.6 | 35.9 -> 33.5 |
    | 2,900-3,400 | 26.8 | 28.5 | 32.5 -> 30.5 |
    | 2,400-2,900 | 29.5 | 29.8 | 27.4 -> 25.4 |

    12 silent blocks. In the worst 10 s (23.8 fps) the preparer uses 91 % of its core and the mixer 84 %.
- **Memory waits and copies of the game's threads (commit f311c60)**, from the 13:12 samples:
  - On the console (2026-12-23 15:52, `PGO=use`, three races, no error): **no clear gain in the frame rate.** A line through
    the stretches under 29.3 fps puts 3,500 draws at 37.7 ms (37.9 before, 39.2 at 585086c), with the stretches 1.3 ms
    apart from it. The render thread went from 32.9 to 29.5 ms there, but it no longer decides the frame. In the 10 s
    reports under 28 fps the preparer takes 33.4 ms a frame (33.6 before) and the executor 27.9 (27.0): less was
    expected of both. A new sampling run has to say why.
  - All of a million commits had their four loops native. 9 silent blocks (12 before).
  - `app/src/effect_native.cpp`: the effect library's commit was 10 % of the executor, most of it in four loops that copy
    float constants with every counter on the stack. Native, the function does the rest. The same memory as the console
    build's function in an emulator, 500 random effects.
  - `app/src/small_alloc.cpp`: C++ allocations up to 512 bytes from free lists of each thread (from nfsmw-nx); malloc was
    about 4 % of the executor. 54 million operations on 6 threads on the PC without a fault.
  - `tools/prefetch_hints.py`, at the end of codegen: four prefetches where the game walks lists of cold records (scenery
    culling, model parts, draw records), about 3 % of the preparer and 4 % of the executor. On the lines there are and
    without branches, so that the functions keep their PGO profiles.
- **Why less work did not show: two threads hold the frame together (2026-12-23)**. From the `[handoff]` lines of three runs
  (the preparer's sleep, and the executor's time from the opening of a list to its end): at 3,000-4,000 draws the preparer
  needs 29-39 ms of its own and sleeps 2-8, the executor's list takes 33-35 ms. One of them faster alone changes little.
  - The executor runs 27 ms of its 33-35: for about 6 it is ready without a core, or waits. A guess was the mixer (0x2A, pinned
    to core 2) keeping it waiting there; `app/src/executor_place.cpp` compared three ways in the game, in turns of two
    seconds, over three races (2026-12-23, commit f3a8b3b). **The guess was wrong**: lists of 34.58 ms as before, 34.40 with
    the executor moved away while the mixer works, 35.10 never on the mixer's core. The last is the worst and cost that
    run frame rate (24.7 against 25.6 fps over 3,400 draws; 21 silent blocks). The old way stays (`nfscarbon_executor_place = 0`).
  - The executor ended 60-70 % of its lists on core 3, which the system shares. The kernel does not tell a thread's time on
    one core (it answers 0): `rex_perfil.log` gives what all four cores did beyond our threads instead.
- **Second sampling run (0605974, 2026-12-23, the same three races)**: 24.9 fps over 3,400 draws, 28.2 at 2,900-3,400, 29.3
  at 2,400-2,900 (sampling costs nothing visible there). What it says of the changes of the day, as shares of the thread:
  - The scenery culling's prefetches worked: 5.3 to 2.7 % of the preparer.
  - The effects' native float constants did not: 9.8 % before, 10.5 % after. 65 % of the function is its twelve other loops,
    which nearly always find nothing to do.
  - The arena up to 512 bytes did not help malloc: 3.1 to 3.7 %, 3.4 of it on one load, the walk through the free pieces for
    about a dozen 13 KB copies of the device a frame.
- **What followed from it (3b90b6d)**:
  - The executor: the effects' textures natively too, and the game's function only when something is left for it; allocations
    up to 16 KB from the arena (64 MB); a 16-bit index list stays in guest memory by the address it had at the call
    (`nfscarbon_deko3d_index_address`): finding its range and copying it was 6 %. The render thread keeps each list's range
    and checks it as it writes the list. One in 128 is checked for changes; one changed list brings the copies back.
  - The preparer: the box against the six planes natively (`app/src/frustum_native.cpp`, 3.0 %); a CRC-32 over the matrix of
    every visible object that the game adds to a global nobody reads, left out (1.2 %); prefetches in four more places
    (`tools/prefetch_hints.py`).
  - Checked outside the console: 24,000 random boxes and 4,800 random effects in an emulator against the console build, the same
    answers, texture calls and memory; 400,000 draws of random lists on ARM code; 14 million allocations on six threads.
  - **The run (2026-12-23, 18:31, the same three races, stock clocks)**: the largest step so far. The player saw no
    fault in the picture.

    | draws a frame | 0605974 | 3b90b6d |
    |---|---|---|
    | 3,400+ | 24.9 fps | 28.4 |
    | 2,900-3,400 | 28.2 | 29.8 |
    | 2,400-2,900 | 29.3 | 30.0 |

    Frames over 34.5 ms: 1,057 instead of 2,217, most of them in the first 20 seconds of a race. At 3,600-4,200 draws the
    preparer needs 33-34 ms of its own (35-40 before) and the executor's list takes 29-32 (34-37); the render thread stays
    at 30-34. All three are now within a few ms of the 33.3 a steady 30 needs, so each has to lose some more.
    0 of 65,536 lists checked had changed since the call; of a million effect commits the game's function ran for 94;
    15 silent sound blocks (11 the run before); no errors. The system and what is not listed takes half a core.
- **After it (8830a88)**, both without touching the functions' flow, so the PGO profile stays good:
  - `tools/single_fma.py`: the game's single precision multiply-adds were a double precision fma rounded again, a chain of
    fcvt, fmadd, fcvt. Where all three operands are singles on every path (9,528 of 10,431) they are now the host's single
    precision fma, which rounds once, as the PowerPC does. About 13 % of the preparer's samples are on float work, most of
    it waiting for such chains. In two files with much of it the fcvt went from 823 to 340 and from 359 to 208. Checked by
    walking random paths through all 1,737 functions: 370,957 converted operations met, every operand a single.
  - Settled meshes are looked at an eighth a frame, not a quarter: 1 MB of guest memory a frame was still read for them. A
    write of under 640 bytes into one can show up to seven frames late; longer ones are seen at once.
  - **The run (2026-12-23, 19:20-19:34, 14 minutes, stock clocks, 720p)**: 29.0 fps over 3,400 draws (28.4 before), 29.9 at
    2,900-3,400, 30.0 below. After the starts the races hold 30. The preparer needs 31-33 ms at 3,400-3,900 draws (33-34
    before). No error, 11 silent blocks, 0 of 262,144 index lists changed. **The speed work ends here** (the player's plan).
    The next run, with the headlight change only (e8606c6, 5 minutes): 29.8 fps over 3,400 draws, 30.0 at 2,900-3,400.
- **The player's test races** are always the same three Race Wars events: crowded with cars, in different surroundings, some
  heavy and some light.
- **For the render thread (measured above)**:
  - An indexed draw's indices are read, widened, ranged and narrowed in one pass: the range is found where the game's thread
    copies them (`IndexRange16`), and `PrepareGeometry` checks it as it writes. A list that changed in between takes the
    old way. Checked on ARM with 200,000 random lists.
  - A tiled texture's samples (up to 32 cold lines each a frame) are read a quarter a frame once settled, as the ranges.
- **What the preparer is made of** (its samples by instruction): 62 % on loads, so memory, not arithmetic. 8 % on the float
  compares: `PPCCRRegister::compare(double)` asks for NaN twice before it compares. `__builtin_isunordered` and the plain
  compares give the same four bits with half the instructions, but the change alters the flow of every function with a
  float compare, whose recorded profiles would no longer match: to go in together with the next PGO recording.

### Settings with this renderer

The game menu (`app/src/menu/`, L + R + Right; roadmap 11) sets them. What each one is here:

| Setting | In the engine |
|---|---|
| Motion blur | `carbon_gpu_motion_blur`: the speed blur's blend is the pixel shader 3B8A8C3126B9085C, its amount the pixel constant **c173.x**, drawn with 0 when off (`carbon_d3d_draw.cpp`). The first try wrote c0.x, where the first renderer's packed constants had it, and took nothing away: the game's value there was already 0 |
| Anisotropic filtering | `renut_anisotropic_filtering` |
| Anti-aliasing, resolution | `renut_aa_handheld` / `_docked`, `banjo_renut_render_height_handheld` / `_docked`; both need the pixel shader of the final composite in `banjo_renut_smaa_after_ps`. In the traced race frames 12BA66BD88654AD6 draws the 1280x720 picture right before the HUD (`app/src/menu/carbon_menu.cpp` sets it since 2026-12-24) |
| FPS limit, scene detail | `carbon_gpu_fps_cap`, `nfscarbon_lod_bias` |

## Steps

1. **Trace** (`app/src/d3d_trace_hook.cpp`, `nfscarbon_d3d_trace = true`): every candidate is wrapped, counted and
   its first calls logged with arguments and return address. The game is not changed. This confirms the map.
2. Carbon's Direct3D structures (the device layout of 2.0.4011), as Most Wanted's `d3d_nfsmw.h` does for 2.0.2135.
3. The renderer behind a setting, the current renderer staying the default: menus, then races.
4. Shaders: the installer page's translation (XenosRecomp, DXC, SPIRV-Cross) and uam on the console.
5. A new PGO profile once the renderer is in place.

## Before the new renderer becomes the default

Each fix made in the current renderer is checked again with the new one, and carried over where it is still needed:

- the second headlight that jumps to another racer for 1-2 frames (the race flash, `carbon_gpu_headlight_guard`)
  **Back with this renderer** (the player, 2026-12-22: a random car seems to flash its headlights in a race), as the guard
  was in the old one. **Solved: held where it comes from, in the game's code** (`app/src/headlight_hold.cpp`, 2026-12-23). sub_82510570 (collector_usa) points two views (9 and 10 of the views at 0x82FD7090) along two
  headlights every frame: the player's, and that of the first car in the list 0x83015BDC that is a racer (+60 -> +1144 is 2),
  drawn (+36 at least 2), not hidden (+96) and has its lights on (+64 -> +12484, bits 0 and 1). 824F3448 gives both to every
  shader as c0-c5. When the first car fails for a frame, the light is the next one's. The choice is now taken over after six
  frames; the log says what failed (`[headlight]`). **The run (e8606c6, 20:06-20:10)**: no flash seen by the player; 16 single
  frames kept, 3.0 s apart to the frame, always the same car, always for the same reason: its byte +96 is 1 for that one
  frame (it is drawn and its lights are on). Who sets that byte every three seconds is not known; it is the game's own;
- shadows;
- reflections and mirrors (their quality is not lowered);
- resolves: the picture-in-picture box and the people that went missing with redundant resolves skipped;
- ~~the road texture that vanishes for 1-2 s~~ **solved with this renderer** (the player, 2026-12-23: it never came in a
  good deal of play). It was the old renderer's.

The hooks outside the renderer (audio, video, render mode, LOD bias, options menu, frame handoff) do not depend on
it. The ring-space wait hook has no use without the ring.

## The first renderer is gone (2026-12-23)

After the runs at 30 fps the player asked for it: "eski renderere bagli ne varsa silebiliriz". Removed: `app/renderer/`,
`mesa/`, the NVK link, the emulated Xenos GPU from the Switch build, `nfscarbon_renderer`, `DEKO3D=`, the Mesa argument of
`tools/build.sh`, the shader pack of pipelines (`tools/make_shader_pack.py`), and two hooks with no use here (the render mode
of `carbon_single_pass`, the D3D trace). What stayed of it:

- `app/src/guest_gpu.cpp`: the GPU's registers and the vblank, the guest-only mode of the old graphics system on its own;
- `carbon_gpu_fps_cap` and `carbon_gpu_vsync`, under their old names so that a player's toml goes on working;
- `sdk/src/ui/switch_vulkan_stubs.c`: "no driver" for the two entry points plume's Vulkan half names, and `posix_memalign`,
  which only Mesa's library had supplied (FFmpeg and `small_alloc.cpp` use it);
- `Active()` in the layer's hooks, always true: taking the question out changes the flow of the hottest hooks, and their
  recorded PGO profiles would not fit any more. It goes with the next recording.

**Checked here**: the tree configured and compiled with GCC 14 for aarch64 against libnx's and deko3d's headers (all but the
generated game code), and the names without a definition compared with the symbols of the last NRO that ran: none is missing.
**On the console** (2026-12-23, 21:24 and 22:54): the build without Mesa runs, with the same speed, no new warning or error.
