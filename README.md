<div align=center>

<img src="extras/banner.png" alt="nfscarbon-nx" width="80%">

</div>
<h1 align=center>Need for Speed: Carbon — Nintendo Switch port (nfscarbon-nx)</h1>

<p align=center>
  <a href="https://kaays.github.io/nfscarbon-nx/"><img src="https://img.shields.io/badge/INSTALL-kaays.github.io%2Fnfscarbon--nx-f29b1d?style=for-the-badge" alt="Install: kaays.github.io/nfscarbon-nx"></a>
  <a href="../../releases/latest"><img src="https://img.shields.io/github/v/release/Kaays/nfscarbon-nx?style=for-the-badge&label=latest" alt="Latest release"></a>
  <a href="#v200-coming-soon"><img src="https://img.shields.io/badge/v2.0.0-COMING%20SOON-d7263d?style=for-the-badge" alt="v2.0.0: coming soon"></a>
</p>

<h2 align=center id="v200-coming-soon">🚧 v2.0.0 is coming soon 🚧</h2>

> [!WARNING]
> **v2.0.0 is not out yet.** The version you can download and install today is **v1.1.0**.
> This page already describes v2.0.0, which is still being made and tested: what is marked **v2.0.0, coming soon** below is
> **not in v1.1.0**. For v1.1.0's speed and settings see
> [its own README](https://github.com/Kaays/nfscarbon-nx/blob/v1.1.0/README.md).

| | v1.1.0: **download now** | v2.0.0: **coming soon** |
|---|---|---|
| Renderer | Vulkan (Mesa NVK) | new, on deko3d, the Switch's own graphics API |
| Race Wars at stock clocks, handheld | 19-28 FPS at 540p | about 30 FPS at 720p |
| Settings | in the game's Options menu | a menu of its own over the game, in 13 languages |
| Updates | by hand or from the installer page | also from the console |
| Editions | all nine | all nine are planned; played on the Collector's Edition (USA) so far |

> [!TIP]
> **Install v1.1.0 in three steps, no RAR and no folders to copy by hand:**
> 1. Open **[kaays.github.io/nfscarbon-nx](https://kaays.github.io/nfscarbon-nx/)** in Chrome, Edge or Firefox on a PC.
> 2. Choose your disc image (`.iso`) or extracted disc folder and press **Full package**: the page finds your
>    edition and saves a ready `nfscarbon-nx.zip` (program, settings, shader pack and your game, all in place).
> 3. Extract the zip into `sdmc:/switch/` on the SD card and start `nfscarbon.nro` with title takeover (hold **R**
>    while starting any game) or a forwarder (see [Install](#install-prebuilt-nro)).
>
> Your game files never leave your computer: everything runs in the browser. For a new version, **Update only**
> makes a small zip without the game files.

An **unofficial, work-in-progress** native Nintendo Switch port of the Xbox 360 version of **Need for Speed: Carbon**
(2006).

It is not an emulator. The PowerPC code of the game's `default.xex` is statically recompiled to C++ with
[ReXGlue](https://github.com/rexglue/rexglue-sdk), compiled for the Switch with devkitA64, and the game is drawn by a
native renderer: Vulkan in v1.1.0, **deko3d**, the Switch's own graphics API, from v2.0.0.

> [!IMPORTANT]
> **Playable.** The game boots, the menus, career, cutscenes and races all work, with sound and videos.
>
> **The renderer changes with v2.0.0.** Up to v1.1.0 the game is drawn with Vulkan on Mesa's NVK driver. The new renderer
> works one level higher: it takes the game's Direct3D calls themselves and draws them with deko3d. The source in this
> repository is already v2.0.0's, and the old renderer and the Mesa driver are gone from it.
>
> Editions: **USA**, **Europe**, **Europe (Nordic)**, **France**, **Italy**, **Germany**, **Spain** and both
> **Collector's Editions** (see [Edition](#edition)).

## Performance

> [!WARNING]
> **v2.0.0, coming soon.** These are measurements of a version still being made, not of the v1.1.0 you can download (its speed
> is the first column of the first table).

The new renderer at the Switch's **stock clocks** (CPU 1020 MHz, GPU 460.8 MHz, RAM 1331 MHz), handheld, **1280x720**,
in Race Wars, the heaviest races of the game. The frame rate is capped at 30
(`carbon_gpu_fps_cap`), as on the Xbox 360.

| Scene | v1.1.0 (Vulkan), 540p | deko3d renderer, 720p |
|---|---|---|
| Race starts, the whole pack on screen | 19 FPS | **29-30 FPS** |
| The rest of the race | 28 FPS | **30 FPS** |
| Menus | 30 FPS | **30 FPS** |

> [!NOTE]
> Averages of two sessions of 14 and 5 minutes (2026-12-23) on the Collector's Edition (USA), with four CPU cores
> ([how](#the-fourth-cpu-core-recommended)) and a [PGO build](#faster-build-with-pgo-recommended). "Race starts" are the
> moments with over 3,400 draws a frame; the lowest ten seconds of the last session were at 29.1. The v1.1.0 column is the
> Collector's Edition (Europe), at a lower resolution.
>
> In 106 minutes of career at the same clocks (2026-12-25) the average was 29.9 FPS. The lowest: one minute with 3,500 to
> 4,100 draws a frame at **27-28 FPS**, held back by the CPU (it was at 648 lines, so the resolution does not help there).

### With the cap at 60, from stock to the highest clocks

`carbon_gpu_fps_cap = 60`, still 1280x720 in handheld mode. The same crowded race every time (up to 4,000 draws a frame), its first
two minutes:

| CPU / GPU / RAM (MHz) | Average | First 10 s, the whole pack | Slowest 1 % of frames |
|---|---|---|---|
| 1020 / 307 / 1331, the console's own GPU clock | 27 FPS | 28 FPS | 16 FPS |
| **1020 / 460 / 1331, the port's default** | **34 FPS** | **28 FPS** | 20 FPS |
| 1326 / 460 / 1331 | 36 FPS | 34 FPS | 20 FPS |
| 1581 / 691 / 1331 | 40 FPS | 37 FPS | 22 FPS |
| 1581 / 691 / 1600 | 45 FPS | 38 FPS | 26 FPS |
| 1785 / 921 / 1600 | 49 FPS | 42 FPS | 28 FPS |
| 1887 / 921 / 1866 | 53 FPS | 47 FPS | 30 FPS |
| 1963 / 998 / 1996 | 57 FPS | 50 FPS | 35 FPS |
| 2397 / 1152 / 2366 | 59 FPS | 56 FPS | 45 FPS |

- **The GPU's clock at stock matters**: at 307 MHz the race is under 30 FPS. The port asks the system for 460 MHz by itself
  (`nfscarbon_switch_gpu_mhz`); "System" in the menu leaves the clock alone.
- **The memory clock gives the most** once the CPU and the GPU are raised: 1331 → 1600 MHz alone is 40 → 45 FPS.
- **Race starts follow the CPU**: 1020 → 1326 MHz alone takes them from 28 to 34 FPS.

> [!NOTE]
> One race at each step, 30 steps in one session of 81 minutes (2026-12-24), Collector's Edition (USA), four cores, PGO build,
> FXAA on, motion blur off; 1-2 FPS between two rows can be chance. All 30 steps are in
> [docs/measurements.md](docs/measurements.md#the-deko3d-renderer-30-clock-steps-with-the-cap-at-60-2026-12-24). Clocks
> above the Switch's own are at your own risk.

- **Race starts are CPU-bound**: the game's own frame preparation runs on one core and takes 31-33 ms of a 33.3 ms frame
  there. This is what the last dips under 30 are.
- **Sound** is clean in races at stock clocks. A few short gaps are left while a race loads.

### Known issues

Of v2.0.0, as it is now:

- **The first start compiles the game's shaders on the console**, behind a window that shows how far it is. The results are
  kept on the SD card, so it happens once. What a scene needs beyond that list is still compiled while playing, once.

Gone with the new renderer: the road texture that disappeared for 1-2 seconds. Fixed since v1.1.0: the flash of light over
the road every few seconds in races (another car's headlight).

## What you need

- A Switch that can run homebrew (custom firmware, Atmosphère).
- **Your own copy** of the Xbox 360 game, one of the nine editions in [Edition](#edition): a disc image (`.iso`) or
  the extracted disc with its `default.xex`. No game files (graphics, sound, video, data) are included here or in the releases.

## Install (prebuilt NRO)

> [!NOTE]
> This installs **v1.1.0**, the latest release, with the previous renderer. v2.0.0 will come the same way.

### The easy way: the installer page

Open **[kaays.github.io/nfscarbon-nx](https://kaays.github.io/nfscarbon-nx/)** in Chrome, Edge or Firefox on a
PC, choose your disc image (`.iso`) or extracted disc folder, and press **Full package**. The page names your
edition, downloads the right build and the shader pack, and saves `nfscarbon-nx.zip` with everything in place
(`nfscarbon.nro`, `nfscarbon.toml`, `shaders/`, and your game in `game_root/`). Extract it into `sdmc:/switch/` and
launch it as in step 3 below. Everything runs in your browser: the game files are never uploaded. For a new version,
**Update only** makes a small zip with the new program, settings and shaders, without the game files.

### By hand (advanced)

Only if you cannot use the installer page: the archives on the Releases page hold the same files.

1. Download the archive for your edition from the [Releases](../../releases) page (USA, Europe, Europe
   (Nordic), France, Italy, Germany, Spain or a Collector's Edition). Each one holds `nfscarbon.nro`, `nfscarbon.toml` and the shader pack (`shaders/`). Each NRO only runs its own disc (see
   [Edition](#edition) to tell yours).
2. Put them on the SD card with the files of your disc:

   ```text
   sdmc:/switch/nfscarbon-nx/
     nfscarbon.nro
     nfscarbon.toml            (settings)
     shaders/                  (shader pack: pipelines built at the first start)
     game_root/                (the files of your disc: default.xex, NFS/, MOVIES/, ...)
   ```

   A `.iso` next to the NRO also works instead of `game_root/`. To extract a disc image on a PC:
   `python3 tools/fase1_extraer.py path/to/game.iso -o game_root`.
3. Launch it with **title takeover** (hold **R** while starting any installed game) or with a forwarder that uses a
   **39-bit address space**. Album (applet) mode does not give enough memory.

Any folder works: the game, saves (`nfscarbon/`), logs (`logs/`) and the pipeline cache are all found next to
the NRO. Achievements are kept in `nfscarbon/achievements/`; at each start the port also writes
`names.toml` there (names, texts and gamerscore read from your `default.xex`), so store apps such as PortZone can
list them (`nfscarbon_achievement_names = false` turns it off). To keep several editions, use one folder each (for example `nfscarbon-nx-usa/`, `nfscarbon-nx-pal2/`, `nfscarbon-nx-fr/`,
each with its NRO, toml and `game_root/`) and one forwarder each.

## Build from source

> [!WARNING]
> **This builds v2.0.0 as it is today: unfinished, and tried on one edition so far.** To build the released version, check out the tag
> [`v1.1.0`](https://github.com/Kaays/nfscarbon-nx/tree/v1.1.0) and follow the README there.

For working on the port (adding a disc, debugging, what is still open), see [docs/MAINTAINING.md](docs/MAINTAINING.md).

Linux or WSL (Windows). Tested on WSL with Ubuntu. You need:

- [devkitPro](https://devkitpro.org/wiki/Getting_Started) with `switch-dev`, which brings devkitA64, libnx and deko3d,
  and `switch-curl` for the update from the console (`sudo dkp-pacman -S switch-dev switch-curl`; without `switch-curl`
  everything builds but the updater);
- CMake 3.25+, Ninja, Python 3.10+, git, zstd, and Clang 20 or newer for the PC tools;
- about 16 GB of RAM (32 GB recommended) and 40-60 minutes for the final link with LTO.

Docker, and the hour-long build of the Mesa driver, are not needed any more.

| Step | Command | Time |
|---|---|---|
| 1. Third-party sources | `python3 tools/fetch_thirdparty.py` | a few minutes |
| 2. Extract your game to `assets/game_root_usa` (ignored by git) | `python3 tools/fase1_extraer.py path/to/game.iso -o assets/game_root_usa` | a few minutes |
| 3. Shader tools for your PC (DXC, SPIRV-Cross, uam) → `out/deko3d_tools` | `bash tools/deko3d_tools.sh` | a few minutes |
| 4. Code generator for your PC → `sdk/out/linux-amd64/rexglue` | `CLANG=clang CLANGXX=clang++ bash tools/build_rexglue_wsl.sh` | ~15 minutes |
| 5. Translate the game to C++ → `app/generated/` (ignored by git) | `bash tools/codegen.sh` | ~5-7 minutes |
| 6. Build the NRO → `app/out/switch-usa/nfscarbon.nro` | `bash tools/build.sh 4` | 40-60 minutes |
| 7. The game's shaders, from your own copy (see below) | `bash tools/deko3d_game_shaders.sh` | a few minutes |

Notes:

- **Step 3** builds the tools that turn shaders into the Switch GPU's format. The renderer's own shaders go through them
  during step 6.
- **Step 4**: the script's header lists the packages. `CLANG`/`CLANGXX` pick the compiler (by default `clang-20`).
- **Step 5** must be run again after any change to `app/nfscarbon_manifest.toml`, `app/overrides.toml` or after
  adding a hook in `app/src`. At the end it prints `hooked functions: N; calls made direct: M`.
- **Step 6** with `4` parallel jobs. More jobs need more RAM. Earlier versions took the Mesa folder as the first argument;
  there is no such argument now. The unstripped executable `app/out/switch-usa/nfscarbon` is kept for
  `tools/symbolize_profile.py`.
- **Step 7**: the game's shaders are game data, so they are not in this repository nor in the NRO: the script takes them out of
  `assets/game_root_usa` and the image step 5 left in `assets/`, and makes `out/deko3d_game_shaders/sd/deko3d_glsl.bin`.
  Copy that file next to the NRO on the SD card; without it nothing of the game is drawn. It changes only when the shader
  tools do, so not at every build. v2.0.0's installer page makes the same file in the browser.
- **Editions**: the folders are per edition (`assets/game_root_<region>`, `pgo_<region>/`, `app/out/switch-<region>`).
  `REGION` picks the edition for steps 5 and 6 (`usa` by default, `pal2` for Europe, `pal` for Europe (Nordic), `fr`, `it`, `de`, `es`, `collector_usa`, `collector_pal`). For
  another edition, run step 5 for `usa` once
  first: the code generator saves each edition's image (`assets/guest_image_<region>.bin`), and `tools/codegen.sh`
  then finds the USA hook addresses in that edition's code (`tools/map_edition.py`) and writes the hooks translated
  for it (`app/src_<region>/`, `tools/region_sources.py`). `tools/build.sh` refuses generated code of another edition.

### Faster build with PGO (recommended)

A profile-guided build was about 25 % faster in the heaviest scenes when it was measured (Race Wars, with the previous
renderer: 20.7 → 25.8 fps), and the speeds above are of such a build. The profile is
not in the repository (it is only valid for the exact sources it was taken from), so each builder makes their own:

1. `PGO=generate bash tools/build.sh 4` builds an instrumented NRO (slower).
2. Play it on the Switch for 15-30 minutes, including a busy race (Race Wars). The profile is written every
   3 minutes to `sdmc:/switch/nfscarbon-nx/pgo/` (`pgo_<region>/` for another edition).
3. Copy the contents of that `pgo/` folder from the SD card to `pgo_usa/` at the repository root
   (`~/nfscarbon-nx/pgo_usa/*.gcda`).
4. `PGO=use bash tools/build.sh 4` builds the final NRO with the profile.

One edition's profile can serve another: after that edition's `tools/codegen.sh`, `python3 tools/carry_profile.py <region>` makes
`pgo_<region>/` out of `pgo_collector_usa/` (`--from` names another source).

Later builds keep the PGO mode of the build folder; `PGO=off` goes back to a plain build. After larger source
changes, take a new profile.

<a id="experimental-the-fourth-cpu-core"></a>

### The fourth CPU core (recommended)

A Switch application normally gets three CPU cores; the fourth is mostly the system's. The game needs more than three hold.
Measured with the same build at stock clocks and 720p (2026-12-23):

| | Three cores | Four cores |
|---|---|---|
| Race starts, the whole pack on screen | 27 FPS on average, moments at 24 and below | 29-30 FPS |
| The rest of the race | 29-30 FPS | 30 FPS |
| Sound in crowded races | breaks up | clean |

The game's threads use every core the process is given. What gives the process core 3 is the launcher
(the forwarder's NPDM), so this needs a HOME Menu forwarder, not title takeover. The forwarder needs a **39-bit address
space**. If it was made with three cores, **4-core mode** in the [game menu](#the-game-menu) (v2.0.0, coming soon) gives it the fourth from its
next start (it writes the forwarder's `main.npdm` in `atmosphere/contents`, and takes it away again when turned off; not
tried on the console yet). Or make the forwarder with four:

1. In [Sphaira](https://github.com/ITotalJustice/sphaira), install a forwarder for `nfscarbon.nro`,
   set its CPU core count to **4** and its address space to **39-bit**. Replace an existing forwarder by deleting it first (the game
   folder, saves and logs on the SD card stay as they are).
2. Start the game from that forwarder. `logs/rex/rex_perfil.log` shows `nucleos del proceso 4
   (mascara 0xF)` when it works.

Other forwarder tools: patch the forwarder's `main.npdm` with `python3 tools/npdm_core3.py main.npdm -o
main.npdm.core3` (highest allowed core 2 -> 3 in both kernel capability tables, nothing else) and put it
at `sdmc:/atmosphere/contents/<forwarder title id>/exefs/main.npdm`.

Core 3 is shared with the system (HOME menu, overlays, background services): not tested in long sessions.

## Settings

> [!WARNING]
> **v2.0.0, coming soon.** The game menu, the update from the console and several of the settings below are not in v1.1.0, whose
> settings are in the game's own Options menu and in
> [its README](https://github.com/Kaays/nfscarbon-nx/blob/v1.1.0/README.md).

### The game menu

**L + R + D-pad right** opens it at any time (the game keeps running: pause first in a race), **+** closes it. Changes apply
at once, or when the menu closes; those marked `*` wait for the next start. It writes them to `nfscarbon.toml`.

- **Settings**: the menu's language (13, with the console's by default), frame rate cap, 4-core mode, handheld GPU clock,
  headlight flash fix, rumble, button layout, sideways Joy-Cons, the console's
  own buttons and a controller as two players (split screen on a Switch Lite), throttle on the right stick, left stick sensitivity, and
  the menu's own buttons, colour, font and background.
- **Picture**: resolution in handheld mode (540p to 720p) and on the TV (720p to 1080p), fixed or dynamic, anti-aliasing
  (SMAA or FXAA) for each, motion blur, [frame generation](#frame-generation-experimental-off-by-default), the upscaling method, texture sharpness, scene detail and brightness.
- **Achievements**: the game's own list.
- **P1-P4 Controls**: the Switch button for each Xbox 360 button, for each player.

**L + R + D-pad down** opens the card of a new version when there is one: a notice says so shortly after the start. It
downloads this edition's file from the [releases](../../releases), checks it, and puts the new `nfscarbon.nro` in place;
your saves and settings stay. `update_check = false` in `nfscarbon.toml` turns the question to GitHub off.

> [!NOTE]
> New, and not played with much yet. The resolution and anti-aliasing rows are new to Carbon altogether; the defaults are
> the game's own picture at 1280x720.

### Frame generation (experimental, off by default)

**Frame generation (LSFG)** in the menu's Picture tab puts a made-up frame between every two real ones: 60 on screen from the
game's 30. The game itself does not run faster and the controls answer a little later. On the console at stock clocks it
holds 60 shown (57-60 in crowded races) with the Performance quality, 52-60 with Quality. **It does not suit this game well**:
the names, times and other thin things over a moving picture come out doubled in the made-up frames.

It uses the shaders of the PC program [Lossless Scaling](https://store.steampowered.com/app/993090/Lossless_Scaling/). No part of
it is in this repository or in the releases: you need your own copy, and the files made from its `Lossless.dll`. If the SD card
already has them for another port (`config/lsfg/Cache/Deko3D/`), there is nothing to do. To make them, with
[Node.js](https://nodejs.org) installed:

```bash
git clone https://github.com/lemasterxar5/blacklight_reswitch
node tools/lsfg_prepare.mjs blacklight_reswitch/installer/wasm/lsfgprep-bundle.js "/path/to/Lossless.dll" lsfg
```

Copy the two folders it makes in `lsfg`, `Performance` and `Quality`, to `sdmc:/config/lsfg/Cache/Deko3D/`. Lossless Scaling 3.3 and
newer keep their shaders in another form, which may not work here: in Steam, choose the `lsfg-vk` branch under the program's
Properties > Betas. Without the files the game shows its real frames only.

### nfscarbon.toml

`nfscarbon.toml` describes each setting. The main ones:

| Setting | Default | What it does |
|---|---|---|
| `carbon_gpu_fps_cap` | `30` | frame rate cap (30 on the Xbox 360; `0` = none) |
| `carbon_gpu_vsync` | `false` | the vblank the game waits for after each frame at 60 Hz; `false` leaves the pacing to the cap |
| `nfscarbon_lod_bias` | `0.6` | scene detail, 0.3-1.0 (1.0 = the game's own): lower values drop small far objects and switch to simpler models sooner, fewer draws in crowded scenes |
| `nfscarbon_headlight_hold` | `true` | another car's headlight stays with its car: no flash of light over the road every few seconds |
| `nfscarbon_switch_gpu_mhz` | `460` | GPU clock asked from the system in handheld mode; `0` leaves the clocks alone (for sys-clk and the like) |
| `nfscarbon_log_clocks` | `false` | with sys-clk or Horizon OC installed, reads the clocks for `rex_perfil.log` too; the console's clock service takes few connections and takes the console down with one too many, so only for a measurement |
| `nfscarbon_prepare_shaders` | `true` | the first start compiles the shaders before the game runs; `false` while playing |
| `nfscarbon_switch_ram_1600` | `true` | leaves the RAM clock alone; `false` holds it at 1331 MHz in handheld mode |

The previous renderer's settings (`carbon_gpu_render_scale`, `carbon_gpu_antialiasing` and the
others; not `carbon_gpu_motion_blur`) do nothing now, and an older `nfscarbon.toml` that has them still works.

## How it works

| Folder | Contents |
|---|---|
| `app/` | The game: ReXGlue manifest, code generator options, hooks, Switch settings, CMake project |
| `app/src/deko3d/` | Carbon's layer for the renderer: the game's Direct3D functions it takes over |
| `app/src/menu/` | The game menu and the update from the console (nfsmw-nx's, with Carbon's settings) |
| `app/renut/` | The renderer itself (renut_nx_ultimate_base, as nfsmw-nx carries it) |
| `app/thirdparty/` | plume with its deko3d back end, uam (the shader compiler that runs on the console), XenosRecomp, SMAA |
| `sdk/` | ReXGlue SDK with nfsmw-nx's Horizon (Switch) layer: memory, threads, audio, input, presentation, profiler |
| `tools/` | Extraction, code generation, the shader chain, build scripts, profiler symbolizer |
| `docs/` | Measurements on the console and renderer notes |

1. **The game's code**: `rexglue codegen` translates `default.xex` to C++ with `app/nfscarbon_manifest.toml`
   (the function list from nfs-carbon-recomp). `tools/direct_calls.py` makes calls between unhooked functions
   direct, so LTO can inline them. The generated code is never committed.
2. **The Switch layer** (`sdk/`): the one nfsmw-nx runs on the console, almost unchanged.
3. **The renderer**: the game's own Direct3D keeps running, but its functions that talk to the GPU (draws, clears,
   resolves, fences, presents) are hooked (`app/src/deko3d/`), and each draw goes with its state to the renderer
   (`app/renut/`), which records it for deko3d on a thread of its own. The previous renderer read the finished GPU command
   list back instead, packet by packet. The game's shaders are translated on the PC (XenosRecomp, DXC, SPIRV-Cross) to
   GLSL, and uam compiles them on the console the first time they are used.
4. **Hooks** (`app/src/`): the frame handoff between the game's two render threads sleeps instead of `Sleep(0)` (ported
   from nfsmw-nx), the audio mixer thread priority, a watch on the game's audio server that rescues stalled packets,
   native versions with the same results of the hottest loops (audio, vector math, effect parameters, visibility test), an
   allocator with a free list for each thread, and a tolerance for indirect calls the analysis missed.
5. **Audio decoding** (`sdk/src/audio/`): XMA through FFmpeg, the first frames of each stream on the calling thread
   and the rest on a worker.
6. **Build**: LTO, the hottest functions grouped at the start of the code (`app/function_order.ld`) and, optionally,
   a profile-guided build (see [Faster build with PGO](#faster-build-with-pgo-recommended)).

## How to help

The port is split into independent pieces in **[docs/roadmap.md](docs/roadmap.md)**: what each one is, what has
been measured so far, and where to start.

When something goes wrong, please [open an issue](../../issues/new/choose) with:

- the clocks you used (CPU / GPU / RAM) and whether the fourth core was enabled;
- `sdmc:/switch/nfscarbon-nx/logs/nfscarbon_*.log` and `logs/rex/rex_perfil.log`;
- for a crash, the Atmosphère report from `sdmc:/atmosphere/crash_reports/`.

To see where a thread spends its time, put an empty file `perfil_pilas.flag` in `logs/rex/`, play for a minute,
and run `python3 tools/symbolize_profile.py rex_perfil.log app/out/switch-usa/nfscarbon` on the PC with the same
build. See [CONTRIBUTING.md](CONTRIBUTING.md).

Review changes before relying on them: corrections and pull requests are very welcome.

## Edition

Nine editions, each with its own NRO. All are discs without title update. To tell yours, compare the SHA-1 of the
disc's `default.xex` (`sha1sum default.xex`) with the table. All have Title ID `454107EC`.

| Edition | Disc | Build | Media ID | `default.xex` | SHA-1 |
|---|---|---|---|---|---|
| USA | `Need for Speed - Carbon (USA) (En,Es)` | `REGION=usa` | `51D2B53F` | 0.0.0.1 | `75ed29cfde2af689fb4f0615d743c07cab31b9da` |
| Europe | `Need for Speed - Carbon (Europe)` (English) | `REGION=pal2` | `3C3F70AC` | 0.0.0.2 | `1092188030919ba25994094dad0dfc8c15a14dc8` |
| Europe (Nordic) | `Need for Speed - Carbon (Europe) (En,Nl,Sv,Da,Fi)` | `REGION=pal` | `573FDB37` | 0.0.0.4 | `90c2181d9f67612b017da1ce23b07d735e2d3f58` |
| France | `Need for Speed - Carbon (France)` | `REGION=fr` | `3255F557` | 0.0.0.5 | `3c7ff8665b503c544da65f1a01d84b155e822d53` |
| Italy | `Need for Speed - Carbon (Italy)` | `REGION=it` | `7D255249` | 0.0.0.10 | `1f0cc79777b0cb6f332ea61f363ea93e86349dd3` |
| Germany | `Need for Speed - Carbon (Germany)` | `REGION=de` | `4F470143` | 0.0.0.6 | `e68337df51b659eb86ad565b3a4c430fa6c7e0f0` |
| Spain | `Need for Speed - Carbon (Spain)` | `REGION=es` | `1E40F7A2` | 0.0.0.9 | `ac5be143c59452c8d52e3da8150a6a14da254db8` |
| Collector's Edition (USA) | `Need for Speed - Carbon - Collector's Edition (USA) (En,Es)` | `REGION=collector_usa` | `1F8BEB88` | 0.0.0.7 | `0f685c38fc972972be36f3ce63e85e2e77f84a59` |
| Collector's Edition (Europe) | `Need for Speed - Carbon - Collector's Edition (Europe)` | `REGION=collector_pal` | `5E74E60D` | 0.0.0.11 | `2020cfe3f0df44ded6cdd7c164542ab18d886ee2` |

**Europe (Nordic)** was the first edition added after USA, and the one the multi-edition support was built and
tested with: its code is the same build of the game with small changes (functions moved by up to 4 KB), so the
USA function list and all the USA hooks were carried over by matching the code of the two images
(`tools/map_edition.py`). The game asks for the language at the first start.

**Europe** (the English-only European disc) was made the same way from USA and Europe (Nordic)
(`tools/make_edition_manifest.py`). One function needed its bounds set by hand: its switch table lands on a 64 KB
boundary there and the code generator missed it.

**France, Italy, Germany and Spain** were made from USA, Europe and each other the same way. Two things needed more:
- the this-adjust thunks (two instructions reached through a vtable) are packed in a different order on each disc,
  so they are all declared from the disc itself (`tools/add_thunks.py`): the French disc could not start a race
  without one of them;
- groups of identical small functions cannot be matched by their instructions, so they were added by hand.

All run at about the same speed as USA with the fourth core and a profile-guided build. The game's own menus and
subtitles are in the disc's language.

**The Collector's Editions** (USA and Europe) are the same build with the extra cars, races and vinyls added, which
moves the code after about 0x821DF800. They were made the same way, from their region's normal disc first; the
Europe one needed the same hand-set function bounds as Europe, moved by 0x1D0 (`docs/collectors_editions.md`).

A disc whose `default.xex` has the same SHA-1 as one in the table above works with that NRO.

## Credits

### A special thank you to StevensND

This port would not be where it is without **[StevensND](https://github.com/StevensND)** and his port of
[Need for Speed: Most Wanted](https://github.com/StevensND/nfsmw-nx). His work is under nearly every part of this one: the
Switch layer of the SDK, the toolchain, the installer page, and the way to a renderer on deko3d, which he had running in
Most Wanted first and which this port follows step by step. When something was wrong here, the answer was often already in
his code or in his notes. Going from 19 FPS at 540p to 30 FPS at 720p on a console at stock clocks is owed to his solutions
more than to anything else. Thank you for sharing them. If you like this port, have a look at his.

### Need for Speed: Carbon

- **Electronic Arts and EA Black Box**: the creators of Need for Speed: Carbon.
- **[Sampreeth004](https://github.com/Sampreeth004/nfs-carbon-recomp)**, nfs-carbon-recomp: the recompilation this port
  started from (the function list, the first hooks, the tools around them) and the Vulkan renderer it drew with up to
  v1.1.0.
- **[zofo007](https://github.com/zofo007/NFS-Carbon-NX)**, NFS-Carbon-NX (GPL-3.0): the video decoding through FFmpeg
  (`app/src/video_hook.cpp`, `video_wmv3.*`), the fast audio sample unpack (mode 1 in `app/src/audio_native.cpp`) and the
  scene detail hook (`app/src/lod_bias_hook.cpp`).

### The renderer

- **[StevensND](https://github.com/StevensND/nfsmw-nx)**, nfsmw-nx 2.0.0: the renderer as this port carries it, the model
  for Carbon's own layer, and the shader chain.
- **[ChanseyIsTheBest](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base)**, renut_nx_ultimate_base: the
  renderer on deko3d that nfsmw-nx 2.0.0 and this port are built on, with the fixes of all the ports gathered in it.
- **[masterspike52](https://github.com/masterspike52/reNut)**, reNut: the renderer it all comes from.
- **[renderbag](https://github.com/renderbag/plume)** and contributors: plume, the graphics layer under it.
- **[fincs](https://github.com/devkitPro/deko3d)**: deko3d, and uam, the shader compiler that runs on the console, with
  code of the **[Mesa](https://mesa3d.org)** project in it.
- **[hedge-dev](https://github.com/hedge-dev/XenosRecomp)**: XenosRecomp, which translates the Xbox 360's shaders.

### The ground it stands on

- **[Tom Clay](https://github.com/rexglue/rexglue-sdk)**, the ReXGlue SDK, built on the work of the
  **[Xenia](https://xenia.jp)** team.
- **[madelrandel-blip](https://github.com/madelrandel-blip/NFSMW-Recompiled)**, NFSMW Recompiled: the project nfsmw-nx
  started from.
- **[devkitPro](https://devkitpro.org)** and **[switchbrew](https://github.com/switchbrew/libnx)**: devkitA64 and libnx.
- **[danfromtico](https://github.com/danfromtico/mesa-switch)** and **[NaGaa95](https://github.com/NaGaa95/mesa-switch)**,
  mesa-switch: the Vulkan driver of every version up to v1.1.0.
- FFmpeg and the other libraries in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Legal

Unofficial fan project, no affiliation with Electronic Arts or Nintendo. "Need for Speed" is a trademark of Electronic
Arts Inc. The icon and the banner show the game's artwork and logo, © Electronic Arts. Apart from them the source tree contains no
assets or program code from the original game, and nothing generated from it: building translates the game's code on the
builder's own computer from their own copy. Users must provide their own legally obtained copy of the game. Running
homebrew requires custom firmware, which violates Nintendo's terms of service and can get a console banned.

Source code under GPL-3.0 (see [LICENSE](LICENSE)), inherited from nfsmw-nx and NFSMW Recompiled. The SDK keeps its
BSD-3-Clause license, and plume, XenosRecomp and SMAA MIT ([THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)).
