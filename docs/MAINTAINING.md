# Maintaining nfscarbon-nx

A handover for whoever works on this port next (a person or an AI assistant): how it is built, how a new
disc is added, how problems were found, and what is still open. Read it together with the README.

## The build, in one paragraph

ReXGlue turns the game's PowerPC `default.xex` into C++ (`tools/codegen.sh`, output in `app/generated/`), which is
compiled with the SDK (`sdk/`), the deko3d renderer (`app/renut/`, `app/thirdparty/`) with Carbon's layer for it (`app/src/deko3d/`;
[deko3d-port.md](deko3d-port.md)) and the port's own code (`app/src/`) into one NRO (`tools/build.sh`). Each disc ("edition", `REGION`) has its own function list
(`app/nfscarbon_manifest_<region>.toml`) and code generator options (`app/overrides_<region>.toml`).

```
REGION=<region> bash tools/codegen.sh                     # after a pull that touched manifests or hooks,
                                                          # and always when switching edition
REGION=<region> [PGO=generate|use] bash tools/build.sh <jobs>
```

- `tools/deko3d_tools.sh` once, for the shader tools; `REGION=<region> tools/deko3d_game_shaders.sh` makes the game's shaders
  (`deko3d_glsl.bin`, beside the NRO) from its files. The NRO holds none of them and is not built again for them. When the
  package's form or the translator changes so that old packages no longer fit, raise `TAG` in
  `tools/deko3d_shader_package.py` and `kInstalledTag` in `banjo_renut_deko3d.cpp` together.
- The first start's list: `pipeline_seed.bin` beside the NRO, a `pipeline_list.bin` from a console that has played a good
  deal. `tools/package_release.sh` puts `out/pipeline_seed.bin` in the zips when it is there.

- `app/generated` holds one edition at a time; `build.sh` refuses to build another one ("app/generated is for
  'pal2', not 'usa'"). Run codegen for the edition first.
- Editions: `usa`, `pal2` (Europe), `pal` (Europe (Nordic)), `fr`, `it`, `de`, `es`, `collector_usa`,
  `collector_pal`. The disc goes in `assets/game_root_<region>/`. Table with SHA-1s: README, Edition.
- PGO: `PGO=generate` writes profiles to `sdmc:/switch/nfscarbon-nx/pgo_<region>/` while playing; copy the
  `.gcda` files straight into `pgo_<region>/` at the repo root (not into a subfolder) and build with `PGO=use`.
  25-30 varied minutes are enough (menus, a cutscene, 2-3 Race Wars, a normal race, a pursuit, a canyon duel):
  the profile is about ratios, not length. PGO gives about 15-20 % in crowded scenes and nothing at the 30 cap.
- The version is `NFSCARBON_VERSION` in `app/CMakeLists.txt`: the number the HOME menu shows (author "Kaays") and the one
  the updater compares with the latest release's tag. It is baked in at build time, so every edition must be rebuilt for a
  new number.
- Test machine: Switch Lite, CPU 1683 / GPU 844 / RAM 2133 MHz, four cores (Sphaira forwarder with 4 cores and a
  39-bit address space).

## Hooks and editions

- A hook defines `sub_8XXXXXXX` (overriding the weak generated one); `__imp__sub_8XXXXXXX` is the original. Guest
  functions it calls are declared with `REX_EXTERN(sub_X)`; memory goes through `REX_LOAD/STORE_*`.
- Hook sources are written with **USA** addresses and listed in `app/hooks_usa.txt`. For another edition,
  `codegen.sh` maps every address (`tools/map_edition.py`) and writes translated copies to `app/src_<region>/`
  (`tools/region_sources.py`). A source with one unmapped address is left out for that edition, so check the
  codegen output: as many "hook sources translated" as `src/` lines in `hooks_usa.txt` means all of them.
- `tools/all_regions.sh [jobs]` runs codegen and build for every extracted edition and writes
  `out/regions/report.txt` (hooks mapped, sources left out, PGO, build result) and one NRO per edition;
  `tools/package_release.sh` then zips each NRO with `app/nfscarbon.toml` for the release.
- `app/CMakeLists.txt` has an explicit source list: a new `.cpp` must be added there (and to `hooks_usa.txt` if it
  names game addresses).

### Adding a new disc

1. Identify it: SHA-1 of `default.xex`, version, Media ID, entry point (see `docs/collectors_editions.md` for how
   they were read). If the SHA-1 matches a known edition, that NRO already works.
2. `tools/compare_images.py <known> <new>` (images in `assets/guest_image_<region>.bin`, written by codegen) tells
   whether the code is the same layout or moved.
3. Moved: `tools/make_edition_manifest.py --region <new> --disc "<name>" --sources <closest first>,...`. It carries
   the hand-declared functions whose code matches uniquely, and functions with hand-set bounds with their switch
   tables when the code matches. If it says "bounded function differs here, add it by hand", find the function in
   the new image (same instructions, shifted) and move its bounds and tables by hand after checking the
   instructions they point at (done for `collector_pal`).
4. `tools/add_thunks.py --region <new>`: declares every this-adjust thunk (two instructions reached from a vtable).
   Their order differs per disc; a missing one made the French disc unable to start a race.
5. Groups of identical small functions are skipped by the unique match. Compare every source manifest entry with
   the new image (same 48 bytes at the address shifted like its nearest matched neighbour; the previous
   instruction a `blr`, `b` or `bctr`) and add them by hand. The German disc called three of them (the group around
   0x82189548) before this was done.
6. Codegen, test build, play: first video, menus, a race. A call to a missed function is skipped and written to
   `unregistered_targets.txt` next to the NRO; its address tells what to add.

## Finding problems

Logs are in `logs/` next to the NRO: `nfscarbon_*.log` (renderer and port), `rex/rex_perfil.log` (10-second
profile: CPU per thread, audio counters, clocks; the last five sessions are kept), `rex/rex_crash.log`.

The renderer's own debug keys are in `app/renut/renut_engine/gpu/banjo_renut_tuning.cpp` (`*_diag_*`); what was learned with
them is in [deko3d-port.md](deko3d-port.md). A run with a lot of logging writes to the SD card and stalls the game, so use
them only for the scene being looked at.

## How the past problems were solved (and what they teach)

Rows and notes that name `carbon_gpu_*` keys are about the first renderer (Vulkan, up to v1.1.0), which is no longer in the
tree (it is in the history up to 3e94783).

| Problem | Cause | Fix |
|---|---|---|
| Europe crashed at the first video | a function with two switch tables crossing 0x827D0000; the scanner cut it there | bounds and tables by hand in `overrides_pal2.toml` |
| French disc never started a race | a this-adjust thunk not found (`unregistered_targets.txt`) | `tools/add_thunks.py` for every edition |
| Car shadow slid behind the car at low fps | vertex cache checked unchanged pages every 4 frames; the game rewrites the shadow every frame | check every frame; buffers that changed before checked on every draw (no fps cost) |
| Neville hidden in the garage cutscene (tuner/muscle) | depth clamp on in every pipeline: geometry behind the camera inside the car stretched across the screen | clamp only when the game sets `PA_CL_CLIP_CNTL.clip_disable` |
| Sound crackled after HOME/sleep until restart | the SDK audio worker slept 500 ms more after a timed-out wait; when the suspend fell inside that wait the game's audio stopped, the audio server rescue fired and freed packets still playing | no extra sleep; the rescue ignores the time away; audio output restarted on return |
| The whole console went down (Atmosphère: `pcv` 2011-0102, then `hoc-clk`, `ptm`, `Bus`) at the end of an hour's session | the console's clock service (pcv) has few sessions and aborts when they run out ([Horizon-OC #132](https://github.com/Horizon-OC/Horizon-OC/issues/132)); Horizon OC holds some, and the port's profiler held four all the time and opened one more every 30 s | no session is kept; with a clock module installed none is opened (`HayModuloDeRelojes`, `sdk/src/ui/switch_sysclk.cpp`); `nfscarbon_log_clocks` for a measurement |
| Speed blur could not be turned off | the blend shader `0xD92CA043533999AF` reads c0.x; with packed constants c0 is `float_constant_map[0]`, not register 0 | `carbon_gpu_motion_blur` zeroes it in that draw's copy |
| Menu freeze on the Challenge Series screen | `RWAudioCore` spinning at 100 % | watchdog lowers it to 0x3B (`sdk/src/ui/switch_perf.cpp`) |

Lessons: compare the per-draw trace with the frame picture before guessing; when something happens "only
sometimes", look for a phase or a race with a timer; read the counters in `rex_perfil.log` (audio "solicitudes sin
datos" = frames requested and not delivered) before changing code. Two wrong guesses were made on the way and are
worth knowing: user clip planes (now supported, but the game does not use them there) and the guest clock jump
(reverted: not the cause, and it also skipped a real 1.6 s stall at boot).

The "white flash" in races (2026-11) was chased over many test sessions and left alone: one nearby AI car lights the scene from
behind for one frame about every 3 s, like a headlight flash. The frame pictures show correct geometry and textures,
and the renderer shortcuts were ruled out one by one (ZCULL, the NVK draw-path improvements, the texture bind carry
checked bind by bind). It is most likely the game's own; if someone shows it is not, compare with Xenia first.
The debug cvars written for it (`carbon_gpu_flash_watch`, `_flash_capture`, `_watch_ps`, `_texture_bind_verify`) were
taken out again; they are in the history from commit 89a380a on.

Cause found 2026-12-18 with `carbon_gpu_light_watch` (light_watch.bin, the constants of the world's headlight pass,
ps 2B523F819FA65EDE): c0/c2/c4 are the player's headlight (direction, position, up) and c1/c3/c5 a second headlight,
another car's. In races the game moves that second headlight to a different car for exactly one frame every 3.0 s and
back the next (13 times in the recording, jumps of 60-370 m). That frame lights the road around the player.
`carbon_gpu_headlight_guard` (on) holds those jumps (1-2 frames); a change of car is taken once it has lasted 6
frames. Holding only the light pass was not enough: the same values light the world and the cars through other
shaders. The guard learns them by exact match during races (log: "has the second headlight in c3"; on Dec 18:
ps F8942C71B35D8220, C5498BE895F193FC, 7F19F5A91CE17391, 97BAB78B539D43D8) and edits their constants in held
frames. With all of them learned (Dec 18 16:06): three Race Wars races, no flash seen. Debug: `carbon_gpu_light_watch`,
`carbon_gpu_flash_probe`. Whether the Xbox 360 shows the same is still not known.

## Still open

- ~~The road texture disappears for 1-2 s and comes back~~ (v1.x's renderer; seen once in a normal session, 2026-11-27).
  **Solved with the deko3d renderer** (the player, 2026-12-23).
- ~~Crowded race starts at 19-20 FPS at stock clocks~~: 29-30 at 720p with the deko3d renderer (2026-12-23). The game's
  preparation thread is still the limit there.
- **With the next PGO recording** (not worth one by itself): drop the question `nfscarbon::d3d::Active()` and the way round
  it from every hook of `app/src/deko3d` (one renderer is left, but the recorded profile knows the hooks by that shape), and
  the cheaper float compares (deko3d-port.md).
- Black frames at race starts: seen long ago, not since.
- **Switch video clips drop 2-5 FPS on battery** ([#4](https://github.com/Kaays/nfscarbon-nx/issues/4)): the game
  looks fine but the saved clip stutters; on the charger the clip is smooth (CPU 1683 / GPU 921 / RAM 1600). Likely
  lead: the fourth CPU core the port uses is the one the system keeps for itself, capture and encoding included, and
  on battery there is less margin (RAM 1600). Things to try: higher RAM clock on battery; keeping the busiest game
  threads off core 3; lowering their priority there while a clip is being recorded.
- EA Trax in pursuits (a user request): the game picks its own pursuit score; would need a patch to its music logic.

## Rules this project keeps

- No game files, keys or guest images in the repository; game data is only read for identification and analysis.
- Code taken from another project keeps its source and licence named in the file and in the README credits (GPL).
- Release notes in `docs/releases/v<version>.md`, pasted into the GitHub release.
- The update from the console (`app/src/menu/carbon_update.cpp`) reads the latest release: its tag must be a plain version
  (`v2.1.0`), and each edition's file must be named `nfscarbon-nx-<region>.zip` with `nfscarbon.nro` and `nfscarbon.toml`
  in it, as `tools/package_release.sh` makes them. What the card says is new comes from a comment in the release text that
  GitHub does not show (up to 6 short lines a language: en fr de it es pl ru pt ja ko zh-Hans zh-Hant tr; without it, the
  text's first lines that start with a dash):

  ```
  <!-- nfscarbon-nx-news
  {"en": ["Faster race starts"], "tr": ["Yarış başlangıçları daha hızlı"], "shaders": 1}
  -->
  ```

  `"shaders"` is `kShaders` in that file. When a version needs a new `deko3d_glsl.bin`, raise both: consoles then send the
  player to the installer page instead of updating by themselves.
- The installer page is published with a release, or by hand from the Actions tab; not on a push (`installer/README.md`).
  Before a release, try it on this computer with the new zips and a real disc. After a change to XenosRecomp, to
  `tools/shader_containers.h` or to the versions in `tools/deko3d_tools.sh`, build its WebAssembly modules again
  (`installer/wasm/src/build_wasm.sh`); the two Python tools are taken from `tools/` as they are.
- To try an update without a release: put GitHub's answer (JSON, with the zip's path on the SD card as
  `browser_download_url`) on the SD card and set `update_url = "/path/to/it.json"` in `nfscarbon.toml`.
