# Measurements on the console

Up to "The deko3d renderer" at the end, everything here was measured with the first renderer (Vulkan on NVK, up to v1.1.0).

Every number here comes from the renderer's own stats (`carbon_gpu_stats`, one line per 5 s in
`logs/nfscarbon_NNN.log`) and the SDK profiler (`logs/rex/rex_perfil.log`, per thread CPU). Stock clocks:
CPU 1020 MHz, GPU 460.8 MHz, RAM 1331/1600 MHz. Target: 30 fps at stock.

## Session 1 (2026-10-16), first build

Edition: USA, Media ID `51D2B53F`. Settings: `nfscarbon.toml` as shipped (fps cap 30, render scale 100,
reflection faces 2, mirror half rate).

### Front end (main menu, ~1160 draws/frame)

| setting | fps | GPU ms p50 | CP draw ms (incl. fence wait) |
|---|---|---|---|
| shipped | 25 | 23.8 | 23 (2.5) |
| `carbon_gpu_render_scale = 50` | 30 | 12.0 | 20.5 (0) |
| `carbon_single_pass = true` | 29 | 20.6 | 16 (7); draws/frame 1160 -> 455 |

The menu is GPU bound: at half resolution it holds 30.

### Race (Canyon, ~2000-2700 draws/frame)

| setting | fps | GPU ms p50 | CP draw ms (fence wait) | CP swap ms |
|---|---|---|---|---|
| shipped | 16-20 | 30-38 | 28-35 (5-20) | 8-13 |
| render scale 50 | 16-24 | 11-13 | 22-29 (0) | 5-13 |
| single pass | 17 | 33 | 29 (2.5) | 12 |

Both sides are over the 33.3 ms budget in a race:

- **GPU**: ~35 ms at 1280x720. The biggest item is the 1280x720 scene pass with depth, **3 passes per frame**
  (16-19 ms). `carbon_single_pass` did not change it in the race (still 3 passes, 1080-1360 draws), only in the
  menu. To find out: whether those 3 passes are predicated-tiling strips (removable) or three different views.
- **CPU, renderer thread ("GPU Commands")**: 22-29 ms recording draws even when the GPU is idle (render scale 50),
  about 11 us per draw. 13-18 MiB are uploaded per frame (vertex data copied again every frame, ~1000-1600 arena
  fetches per frame).
- **CPU, game**: in the race the three cores are 174-253 % busy (of 300 %): GPU Commands 40-54 %, RWAudioCore Dac
  38-49 % (10 % in the menu), Main XThread 33-47 %, XMA Decoder 11-16 %. The renderer also waits 2-15 ms per frame
  on the game (`cp WAIT_REG_MEM`).

### Problems seen

- **Pipeline cache never grew past the first boot** (fixed): every session loaded the same 57 KiB cache and a
  2-pipeline warm list, though each session saved 700-900 KiB. Horizon's rename fails when the target exists, so the
  replace silently failed. Effect: all pipelines recompiled every session on a 1 GHz CPU, and draws skipped while
  they compiled (`skipped per frame: pipeline=11` to `260`): black screen at the countdown, road appearing late,
  missing loading animation.
- **Intro videos slow, audio fine**: the intros are WMV (`MOVIES/*.wmv`), decoded by the game's own recompiled XDK
  decoder. nfsmw-nx had the same problem and replaced that decoder with FFmpeg (its `nfsmw_video_wmv3.cpp`).
- **Crackling audio in races, worse on crashes, also with overclock**: the host audio output shows no underruns
  and no clipping (`rex_perfil.log`), so the noise is produced inside the game's mixer. Not explained yet.

## Session 2 (2026-10-16), pipeline cache fix

Second boot after the fix: `loaded pipeline cache (1509 KiB)`, `pipeline warm-up: 119 pipelines queued`,
no draws skipped for pipelines. Canyon race and road textures fixed; a short freeze remains when the player takes
control at the start.

| scene | fps | draws/frame | upload MiB/frame | GPU ms p50 | CP draw ms | CP swap ms |
|---|---|---|---|---|---|---|
| Canyon race | 15-18 | 1300-1950 | 9-13 | 34-40 | 31-39 | 10-14 |
| Race Wars (crowded) | 6-12 | 3500-7000 | 28-65 | 38-46 | 38-84 | 19-35 |

Race Wars doubles to quadruples the draws (crowd, cars) and the renderer thread scales with them: CPU is the main
limit there. Next measurement: where the draw time goes (`carbon_gpu_draw_profile`).

## Session 3 (2026-10-16), draw CPU profile

Intro videos (loading animation, EA logo) now play through, slowly. Shadows still trail the car for a moment;
`carbon_gpu_skip_redundant_resolves = false` did not change that.

Renderer thread, ms per frame (`carbon_gpu_draw_profile`):

| scene | draws | state | pipeline | textures | indices | vertices | constants | record | swap |
|---|---|---|---|---|---|---|---|---|---|
| menu | 1160 | 1.2 | 1.0 | 2.8 | 6.5 | 2.5 | 2.9 | 4.2 | 4 |
| Canyon | 1500-2100 | 1.1-1.6 | 1.0-1.3 | 3-4 | 1.6-2.3 | 2.7-3.7 | 2.2-3.0 | 4-5 | 10-14 |
| Race Wars | 3400-3700 | 3.1 | 2.6 | 8.5 | 6.6 | 6.0 | 7.3 | 10.6 | 21-26 |

About 13 us per draw spread over every phase (no single hot spot), plus a swap that grows with the draws
(4 ms in the menu, 21-35 ms in Race Wars). Constant uploads were 4 KiB per draw and stage whatever the shader
reads: 10.5 MiB per frame in the menu, 26-58 MiB in Race Wars. Now sized to the shader's constant count; the swap
is split into submit and presenter to see what grows.

## Session 4 (2026-10-16), swap breakdown: the fps cap overslept

Race Wars swap 25-35 ms per frame, of which submit 0.1 ms and presenter 0.8-1 ms. The rest was the fps cap
(`carbon_gpu_fps_cap = 30`): when a frame was more than two periods late it restarted the schedule from now and then
added a full period, so it slept 33 ms. Frames of 70 ms became ~103 ms (9.7 fps instead of 14.3), and at 50 ms
work one frame in four slept (15.7 instead of 20 fps). Simulated old vs fixed: 40 ms work 21.7 -> 25.0 fps,
50 ms 15.7 -> 20.0, 70 ms 9.7 -> 14.3. Fixed: a late frame restarts the schedule without sleeping.

Constants stay 24-59 MiB per frame after sizing them to the shader: Carbon's shaders declare ~250 constants, so
nearly every draw really uploads ~4 KiB per stage. Next: upload only the constants the game changed.

Shadows trailing the car: not `skip_redundant_resolves`, `mirror_half_rate` or `reflection_faces`.

## Session 5 (2026-10-16), fps cap fixed

Race Wars 12.9-13.1 fps (was 9-11), swap 1.3 ms (was 21-35), fps cap sleep 0. Canyon/menu 23-25.
With `carbon_gpu_vertex_arena_mb = 0`: Race Wars 11.4-11.7 fps, shadows unchanged, so the arena is not the cause.
Shadows trail less with `carbon_gpu_mirror_half_rate = false` and `carbon_gpu_reflection_faces = 6`, still there.

Race Wars now: renderer thread draw 45-48 ms, GPU 38-44 ms per frame.

Next build: code generator options on (`cr_as_local`, `non_volatile_as_local`, `xer_as_local`, `ctr_as_local`)
and the function 0x822AF8A0 added. Checked on the PC: codegen runs (347 files), calls made direct 142,521 ->
110,207 (the register save/restore helpers are gone), sample files and the hooks compile.

## Session 6 (2026-10-16), boot crash with the register options

With all four options on, the game crashed at boot right after loading the pipeline cache:
`Unhandled guest access violation: read of guest 0x00000064` (null pointer + 100). The second test meant to have
`non_volatile_as_local` off ran the same binary (same module id in both crash reports): the option is read by the
code generator, so it needs codegen and a full build.

Reads of registers before they are written in the generated code (nfsmw-nx's `tools/lee_antes.py`): with
`non_volatile_as_local`, 160 functions take r23-r31 from the function that jumps to them (almost all exception
handler chunks, `r12 = r31 + N`), and they got 0. With it off: none for cr/ctr/xer except setjmp (sub_8279D060,
now `share_registers`). Next build: `non_volatile_as_local = false`, the other three on.

## Session 7 (2026-10-16), three register options on

Boots and plays with `cr_as_local`, `xer_as_local`, `ctr_as_local` (`non_volatile_as_local` off). Little change:

| scene | fps | draws | renderer draw ms | fence wait ms | GPU ms p50 | frame ms p50/p95 |
|---|---|---|---|---|---|---|
| menu | 25 | 1409 | | | | |
| Race Wars | 11-18 | 1900-3900 | 50 | 0.1 | 44 | 67/99 |
| Canyon | 15-17 | 1300-2100 | 44 (of which 23 fence) | 23 | 35 | 50/67 |

`rex_perfil.log`, Race Wars: CPU 272-295 % of 300: GPU Commands 77 %, XThread2F448080 73-79 %, RWAudioCore 41-64 %,
Main XThread 37-44 %, XMA Decoder 15-27 %. The CPU is saturated. Canyon: 171-183 %, renderer waits 370-410 ms/s on
GPU fences. Frame times land on multiples of 16.7 ms (vblank).

Carbon has Most Wanted's frame handoff between its two render threads, with the same Sleep(0) loops
(flag 0x82C651C4, preparer sub_824E9948, executor sub_824E9720, list 0x82B8C764; the only Sleep(0) calls in the
game). nfsmw-nx measured 41 % of the preparer in those yields. Next build: nfsmw-nx's fix ported
(`app/src/frame_handoff_hook.cpp`): sleep until the flag changes, executor sleeps instead of spinning on an empty
list, both threads at priority 0x3A. `tools/codegen.sh` now starts from an empty folder, so newly hooked functions
are not left called directly.

## Session 8 (2026-10-16), frame handoff hooks

The handoff works (`[handoff]` lines: the preparer sleeps 1-6.6 s per 10 s instead of yielding, both threads at
0x3A). FPS about the same: Race Wars 13-18, Canyon 16-19.7. Canyon sound mostly fixed (odd on hard crashes);
Race Wars still slow-motion and choppy.

`rex_perfil.log` audio line, "solicitudes sin datos" (the host output asked for a block the game had not mixed):
Race Wars 13-339 per 10 s, Canyon and menu 0. The previous build had the same in Race Wars (35-434). The mixer
thread "RWAudioCore Dac" (40-67 % CPU) runs at 0x3B with the CPU at 270-290 %, and the handoff threads at 0x3A now
preempt it. Next build: the mixer at 0x39 (`app/src/audio_thread_hook.cpp`, thread entry sub_826C6CD0, created by
sub_826C6358 with the name at 0x820510B8).

## Session 9 (2026-10-16), mixer at 0x39

`[audio] mixer thread (RWAudioCore Dac) at priority 0x39 (accepted)`, yet Race Wars still misses 25-453 blocks
per 10 s (mixed 1427-1855 of 1880). With priority it is not starved of CPU, and it stays at 53-67 %: it is waiting
on something else (another thread, a lock or the XMA decoder). Next: stack sampling of that thread
(`perfil_pilas.flag`, names added with `tools/symbolize_profile.py`). Shadow seen in the user's video: a dark patch
beside and behind the car, apart from the car's own shadow.

## Session 10 (2026-10-16), overclock as a measurement

User's results: CPU 1785 / GPU 921 / RAM 2133: 30 fps in many places. CPU 1963 / GPU 1152 / RAM 2133: steady 30.
CPU 1683 / GPU 844 / RAM 2133: 25-30. Race Wars sound is fine with the overclock, intro videos play at normal speed.
So the audio is a whole-CPU problem, not the mixer's priority.

Intro videos (stack samples at 1683 MHz): 71 % of the renderer thread in UploadTexture. The video planes are
uploaded every frame, 3 textures, 25-27 ms per frame, through the generic per-block decode (tiled offset, byte-by-byte
swap and a format switch per texel). Fast path added for formats without conversion: contiguous runs copied at once
with a word-wise endian swap (whole rows when linear, 8-texel / 16-byte groups when tiled). Checked against the generic
loop for 1-16 bytes per block, every endian swap and odd sizes/offsets; about 10x faster on the PC.

## Session 11 (2026-10-16), float constants packed

Stack samples at stock clocks in Race Wars: the mixer thread mixes for ~76 % of its samples and waits for its next
block for the rest; it double-buffers 256-sample blocks (sub_826C6AB0), so it is at most ~10 ms ahead. Being
tested: `nfscarbon_audio_mixer_priority = 43` (0x2B, above the renderer at 0x2C).

Next build: shaders that read float constants only with static indices get them packed (slot k = register
`float_constant_map[k]`), so a draw uploads only the registers its shaders read instead of c0 up to the highest one
(~4 KiB per stage, 25-60 MiB per frame in Race Wars). Shaders with relative addressing keep the whole 256. New log
line: `float constants per frame: N packed uploads, M full, X MiB saved`. The translated GLSL changes, so every
shader is compiled again once (stutter in the first scenes after updating).

## Session 12 (2026-10-16), packed constants on the console; WaitMultiple wakeups

Packed float constants work: nearly every upload is packed (6959-8859 packed vs 0-2 full per frame in Race Wars),
constants per frame 25 MiB → 9-18 MiB, the constants phase 7-8 ms → 3-5 ms at stock clocks. No image problems
reported. Frame rate at stock about the same (Race Wars 12.7-13.5 in that run): the CPU stays saturated.

At CPU 1785 / GPU 921 / RAM 2133 the sound still misses 0-36 blocks per 10 s in Race Wars (stack sampling was on,
which costs CPU). Stack samples: the Audio Worker spends 76 % of its samples inside the game's XAudio callback
(sub_82A4FED0) in KeWaitForMultipleObjects, and the rest in its own WaitAny: both sleeping in the SDK's
`PosixConditionBase::WaitMultiple`, which polled its handles with 1 ms sleeps. Next build: a shared wakeup (an epoch
bumped by every signal and a condition variable) so multi-object waits return as soon as an object is signaled,
still rechecking at least every 1 ms. On the PC: wake latency 494-530 µs → 54-67 µs on average, results and
timeouts unchanged.

## Session 13 (2026-10-16), freeze at the start of a race

With the WaitMultiple wakeups, the game reached the menus at 1785/921/2133 but froze when a race started: the
renderer and the game threads went idle and "RWAudioCore Dac" (the mixer, at 0x39 since session 8) stayed at 100 %
of a core. Most likely a guest spinlock: `xeKeKfAcquireSpinLock` spun with `sched_yield`, and on Horizon a yield
only lets threads of the same priority run, so a lower-priority owner (0x3B) on the same core never releases it.
The new wakeup timing made the race more likely. Fixes: the spinlock really sleeps (20 µs) after 64 failed tries on
the Switch, and the mixer priority is off by default (`nfscarbon_audio_mixer_priority = 0`), since it never
reduced the missing blocks.

## Session 14 (2026-10-18), races finish; freezes at 1683 / 844 / 2133

New target: steady 30 fps at CPU 1683 / GPU 844 / RAM 2133. The race-start freeze is gone (spinlock fix): Race Wars
and a Canyon race played to the end. Sound fine (0-16 missing blocks per 10 s). Canyon 28-30 fps, Race Wars 17-26
at the start, 28-30 later in the race.

The two long freezes (1.25 s at 15:21:34, 3.3 s at 15:26:45) each came right after `vertex arena full (128 MiB,
81,761 / 118,867 buffers): starting over`: a single frame whose time is in Draw but in none of its phases, i.e. in
BeginFrame, which cleared a std::unordered_map of ~120,000 entries, each with three std::vectors (~360,000 frees).
Next build: the arena keeps its entries and page records in flat vectors with an open-addressing index, so starting
over clears three vectors and frees nothing. Checked against std::unordered_map with 1.2 M random inserts, lookups
and erases (no mismatch); clearing 500,000 slots takes ~3.5 ms on the PC.

## Session 22 (2026-10-19), mixer above the renderer

At 1683 / 844 / 2133, three Race Wars of the challenge series (first lap each): missing audio blocks at the start
went from 268-391 per 10 s (mixer at 0x2D) to 59-179, then 0-30 once the pack spreads out. The bad part is now only
the first 20-40 s, when the scene has 3500-5700 draws per frame, the game runs at 19-24 fps and the CPU is at
270-286 % of 300. Stack samples there are flat (no function above ~4 % of a game thread), so the next big step is
fewer draws (the game's LOD) or a higher CPU clock.

## Session 23 (2026-10-23), the fourth core

Sphaira forwarder installed with 4 CPU cores, threads taking the whole process mask (process mask 0xF,
857 of 890 thread samples at 0xF). Race Wars at 1683 / 844 / 2133: missing audio blocks at the start 0, 1, 0, 0
per 10 s (59-179 on three cores), CPU 289-319 % of 400. Frame rate at the start unchanged, 24-28 fps: the
game's frame preparation thread is at 85-87 % of a core there and is now the limit; the GPU needs 21-24 ms.

Mixer measurement: mixing the buses into their output channels costs at most 3.6-4.1 % of a core (start of
Race Wars, 180,000-200,000 bus mixes and 620,000-690,000 gain sums per 10 s). Mixing in stereo instead of 5.1
would save half of that at most, so it is not worth doing; the mixer's time is in the per-voice work.

## Session 24 (2026-10-23), renderer shortcuts off, vertex cache

Four cores, 1683 / 844 / 2133. With `carbon_gpu_mirror_half_rate = false`, `carbon_gpu_reflection_faces = 6` and
`carbon_gpu_skip_redundant_resolves = false` (fixes the choppy boss picture-in-picture box and the people missing
behind the car windows in in-car cutscenes): Race Wars start 25-27 fps after a 5 s load window at 18 fps, then
28-30; CPU 280-296 % of 400; one window with 6 missing audio blocks in the whole session. Same as with the
shortcuts on, within noise.

The 128 MiB vertex arena filled up and started over three times in that session, all in crowded races (one at a
Race Wars start, one around lap 2 of the last Race Wars, where the white flashes were frequent). At 256 MiB it
never filled (peak 227 MiB) and the flashes dropped to one per race, same frame rate. With the arena off (0) the
flash still happened twice and the trailing shadow was unchanged, at 27.1 fps average in crowded windows (27.9
with it on): the arena is neither the flash nor the shadow. 256 MiB is now the default.

## Clock profiles, summary for the README (collector_pal)

Average fps over whole sessions (Race Wars and circuits); "crowded" = race starts with 3000+ draws per frame.
Each row comes from the section of that date below. Add a row per new session; the README table at v1.0.0 is made from this one.

| CPU / GPU / RAM MHz | resolution | crowded starts fps | mid-race fps |
|---|---|---|---|
| 1020 / 460.8 / 1331 (stock) | 540p | 19.1 | 27.9 |
| 1224 / 614.4 / 1600 | 540p | 23.6 | 29.8 |
| 1326 / 691.2 / 1600 | 540p | 25.1 | 30.0 |
| 1326 / 691.2 / 1600 | 720p | 23.5 | 26.4 |
| 1428 / 691.2 / 1600 | 720p | 23.2 | 28.1 |
| 1428 / 768 / 1600 | 720p | 24.4 | 29.3 |
| 1581 / 768 / 1600 | 720p | 26.0 | 28.2 |
| 1581 / 844.8 / 1600 | 720p | 26.0 | 29.4 |
| 1683 / 844.8 / 1866 | 720p | 27.8 | 29.9 |
| 1785 / 921.6 / 1866 | 720p | 27.5 | 29.9 |
| 1963.5 / 1152 / 2366 | 720p | 29.3 | 30.0 |

## Collector's Edition (collector_pal), stock clocks, 540p (2026-11-26)

Reference for the clock profiles to come. CPU 1020 MHz, GPU 460.8 MHz, RAM 1331 MHz; render scale 75
(960x540), car reflections full (6 faces), mirror full rate, scene detail 0.60, fps cap 30;
`audio_xma_kicks_en_linea = 2`, `audio_switch_tramas_en_cola = 16`; native vector math on. Two Race Wars and
a circuit. "Crowded" = 5 s intervals with 3000+ draws per frame (race starts), "mid" = the rest of the races.

| | fps | draws/frame | GPU ms p50 |
|---|---|---|---|
| crowded race starts | 19.1 | 3369 | 36.9 |
| mid-race | 27.9 | 2044 | 32.2 |

Same day, same settings: 600p mid-race 25.5 fps (GPU 36 ms), 480p mid-race 27.4 fps (GPU 27 ms); crowded
starts 19-20 fps at every resolution (the game's preparation thread, ~90-100 % of core 0). Race GPU time fits
~11 ms per frame plus ~39 ms per million pixels. Audio: 29-95 missed packets per session (from hundreds per
start before the inline XMA change).

### Same settings, overclocked: CPU 1224 MHz, GPU 614.4 MHz, RAM 1600 MHz (2026-11-26)

Race Wars and other races, 540p (render scale 75), everything else as above.

| | fps | draws/frame | GPU ms p50 |
|---|---|---|---|
| crowded race starts | 23.6 | 3441 | 27.8 |
| mid-race | 29.8 | 2022 | 24.5 |

Against stock: crowded starts +4.5 fps (19.1 -> 23.6, the CPU clock: +20 %), mid-race at the 30 fps cap.

### Same settings, overclocked: CPU 1326 MHz, GPU 691.2 MHz, RAM 1600 MHz (2026-11-26)

Race Wars sessions, 540p (render scale 75), everything else as above.

| | fps | draws/frame | GPU ms p50 |
|---|---|---|---|
| crowded race starts | 25.1 | 3467 | 26.4 |
| mid-race | 30.0 | 2127 | 23.8 |

Against 1224/614: crowded starts +1.5 fps (23.6 -> 25.1, CPU +8 %); mid-race holds the 30 fps cap with
no dips.

### Same clocks (CPU 1326 / GPU 691.2 / RAM 1600), 720p (2026-11-26)

Race Wars, render scale 100 (1280x720), everything else as above.

| | fps | draws/frame | GPU ms p50 |
|---|---|---|---|
| crowded race starts | 23.5 | 3450 | 38.5 |
| mid-race | 26.4 | 2062 | 37.6 |

GPU-bound at 720p (the CPU waits 16 ms a frame on the GPU fence mid-race): against 540p at the same clocks,
-1.6 fps at crowded starts and -3.6 fps mid-race.

### CPU 1428 MHz, GPU 691.2 / RAM 1600, 720p (2026-11-27)

Race Wars in Wolf's and Angie's territories, 14 minutes, with carbon_gpu_texture_bind_carry,
carbon_gpu_nvk_improvements and carbon_gpu_depth_zcull off (the white-flash test).

| | fps | draws/frame | GPU ms p50 |
|---|---|---|---|
| crowded race starts | 24.0 | 3369 | 38.1 |
| mid-race | 27.6 | 2116 | 35.4 |

An earlier, shorter session at the same clocks with the three on (Wolf's territory only, 26 mid-race
intervals) gave 23.5 / 24.2 fps. At 720p the frame is GPU-bound, so the CPU clock adds little over 1326 MHz,
and the three shortcuts cost no measurable frame rate when off.

### CPU 1428 MHz, GPU 768 MHz, RAM 1600, 720p (2026-11-27)

Race Wars in Wolf's territory, 12 minutes, carbon_gpu_depth_zcull off (white-flash test), the other
renderer settings at their defaults.

| | fps | draws/frame | GPU ms p50 |
|---|---|---|---|
| crowded race starts | 25.2 | 3460 | 36.1 |
| mid-race | 28.0 | 2083 | 34.6 |

Against GPU 691.2 MHz: +1.2 fps at crowded starts, +0.4 mid-race.

### CPU 1581 MHz, GPU 768 MHz, RAM 1600, 720p (2026-11-27)

Race Wars in Wolf's territory, renderer settings at their defaults (carbon_gpu_texture_bind_verify on, a
debug check that costs some CPU).

| | fps | draws/frame | GPU ms p50 |
|---|---|---|---|
| crowded race starts | 26.0 | 3212 | 37.2 |
| mid-race | 28.2 | 2163 | 34.4 |

An earlier session at the same clocks with carbon_gpu_nvk_improvements off gave 24.8 / 26.8 fps (GPU ~2 ms
longer per frame). Against 1428 MHz (GPU 768): +0.8 fps at crowded starts, +0.2 mid-race; at 720p the GPU
sets the pace.

### One session, six clock profiles, 720p (2026-11-27)

Collector's Edition (collector_pal), default settings (no nfscarbon_options.txt, render scale 100), Race Wars and
circuits, 39 minutes; the clocks were changed during the session. Each 5 s interval is matched with the clocks the
profiler read in the same 10 s (intervals at a change left out). The NRO pulled the RAM back from 1600 to 1331 MHz
three times in the first minute (nfscarbon_switch_ram_1600 = false) and then left it to the overclock tool.

| CPU / GPU / RAM MHz | crowded fps (n) | draws | GPU ms | mid fps (n) | draws | GPU ms |
|---|---|---|---|---|---|---|
| 1428 / 691.2 / 1600 | 23.2 (25) | 3618 | 40.6 | 28.1 (98) | 2034 | 34.2 |
| 1428 / 768 / 1600 | 24.4 (15) | 3457 | 36.7 | 29.3 (29) | 2157 | 32.7 |
| 1581 / 844.8 / 1600 | 26.0 (14) | 3460 | 35.4 | 29.4 (41) | 2200 | 31.6 |
| 1683 / 844.8 / 1866 | 27.8 (21) | 3396 | 34.2 | 29.9 (28) | 2155 | 29.6 |
| 1785 / 921.6 / 1866 | 27.5 (9) | 4109 | 32.2 | 29.9 (38) | 1915 | 26.5 |
| 1963.5 / 1152 / 2366 | 29.3 (10) | 3608 | 26.8 | 30.0 (13) | 2120 | 21.4 |

The 1785 crowded intervals had 4109 draws per frame (heavier starts than the other rows). Mid-race reaches the
30 fps cap from 1683 / 844.8 / 1866 on.

### 7e3 render targets as B10G11R11 instead of RGBA16F (2026-12-19, reverted)

collector_usa, stock clocks (1020 / 460.8 / 1331 in all 34 profiler intervals), 720p, dense race areas. The scene
target (k_2_10_10_10_FLOAT) was kept as B10G11R11_UFLOAT (32 bpp) instead of RGBA16F (64 bpp) to halve its bytes.
GPU per race frame did not drop: 48.5 ms median (scene 29.5, other 13.9, resolves 4.1) against 45.6 ms (scene 26.1,
other 14.0, resolves 4.8) the run before; the light pass ps 2B523F819FA65EDE stayed at 8.4 ms. The picture was
washed out with overblown glow (the 2-bit alpha read as 1.0). Render target bandwidth is not what limits the GPU
here; the table above already showed GPU time following the GPU clock far more than the memory clock
(844.8 MHz: 35.4 ms at RAM 1600, 34.2 ms at RAM 1866).

## The deko3d renderer, stock clocks, 720p (2026-12-23)

collector_usa, handheld, CPU 1020 / GPU 460.8 / RAM 1331 MHz, 1280x720, four cores, PGO, scene detail 0.60, fps cap 30. The same
three Race Wars events each time. Average fps by draws a frame, from the renderer's 10 s reports:

| draws a frame | 0605974 | 3b90b6d | 8830a88 (14 min) | e8606c6 (5 min) |
|---|---|---|---|---|
| over 3,400 (crowded starts) | 24.9 | 28.4 | 29.0 | 29.8 |
| 2,900-3,400 | 28.2 | 29.8 | 29.9 | 30.0 |
| under 2,900 | 29.3 | 30.0 | 30.0 | 30.0 |

The lowest 10 s of a race in the last run: 29.1. Sound: 5 blocks without data in that run, none while racing. What each step
changed is in [deko3d-port.md](deko3d-port.md). Other clocks: the next section. The README's first table is made from this one.

**Three cores against four** (the same evening, 78cb34c or later: the first build without Mesa; the same clocks and settings).
Four cores: one race, 2 minutes. Three: two races, 4 minutes.

| | three cores | four cores |
|---|---|---|
| fps, over 3,400 draws a frame | 27.2 | 28.6 |
| fps, 2,900-3,400 | 28.7 | 30.0 |
| fps, 2,400-2,900 | 29.7 | 30.0 |
| lowest 10 s / 2 s of a race | 25.9 / 24.5 | 28.0 / 27.0 |
| sound: blocks asked for and not there | 1,341 | 0 |
| gaps in the sound | 713 | 3 (none while racing) |
| cores 1 and 2 idle at the starts | 0-1 % | 2-3 % (and 10 % of core 3) |

With three cores the mixer waits for the audio server's packet about 600 times in 10 s, 2.4 ms each; with four, 37 at most.

## The deko3d renderer, 30 clock steps with the cap at 60 (2026-12-24)

collector_usa (7760b99), handheld, 1280x720, four cores, PGO, `carbon_gpu_fps_cap = 60`, FXAA, motion blur off, dynamic resolution off,
the other settings at their defaults. One session of 81 minutes: the same crowded race started 30 times, with one clock raised
between two races (`nfscarbon_switch_gpu_mhz = 0`, the clocks set with an overclock tool). `rex_perfil.log` read each step's clocks in
every one of its 10 s samples while racing (one sample in 12 had the next step's in the 1581 / 691.2 / 1600 race).

| CPU / GPU / RAM MHz | average fps | first 10 s | lowest 10 s | 1 % low | frames over 33.3 ms | render thread ms | GPU ms | draws | SoC max |
|---|---|---|---|---|---|---|---|---|---|
| 1020 / 307.2 / 1331 | 27.1 | 28.4 | 23.9 | 15.6 | 78 % | 26.3 | 36.5 | 3147 | 38 C |
| 1020 / 384 / 1331 | 32.3 | 28.4 | 27.4 | 17.0 | 22 % | 23.5 | 30.3 | 2748 | 39 C |
| 1020 / 460.8 / 1331 | 33.7 | 28.5 | 27.6 | 19.9 | 20 % | 24.9 | 28.0 | 2791 | 40 C |
| 1122 / 460.8 / 1331 | 34.9 | 30.6 | 29.4 | 19.9 | 12 % | 23.4 | 27.8 | 2770 | 41 C |
| 1224 / 460.8 / 1331 | 35.6 | 32.6 | 31.5 | 19.1 | 7.5 % | 21.7 | 27.8 | 2737 | 41 C |
| 1326 / 460.8 / 1331 | 35.8 | 33.9 | 32.6 | 19.7 | 6.1 % | 21.3 | 27.8 | 2844 | 42 C |
| 1326 / 537.6 / 1331 | 37.5 | 34.8 | 32.9 | 21.5 | 4.2 % | 22.0 | 26.0 | 2794 | 42 C |
| 1428 / 537.6 / 1331 | 38.1 | 35.1 | 34.2 | 22.3 | 2.7 % | 19.8 | 26.1 | 2700 | 43 C |
| 1428 / 614.4 / 1331 | 38.6 | 34.9 | 34.0 | 22.5 | 2.4 % | 20.9 | 25.1 | 2875 | 43 C |
| 1581 / 614.4 / 1331 | 39.3 | 37.2 | 35.5 | 21.7 | 1.6 % | 20.5 | 25.2 | 2827 | 44 C |
| 1581 / 691.2 / 1331 | 40.4 | 37.2 | 35.4 | 22.3 | 1.2 % | 19.6 | 24.4 | 2736 | 45 C |
| 1581 / 691.2 / 1600 | 45.5 | 38.4 | 38.0 | 26.1 | 0.5 % | 18.5 | 21.5 | 2692 | 45 C |
| 1683 / 691.2 / 1600 | 45.6 | 41.4 | 39.4 | 24.9 | 0.6 % | 18.4 | 21.6 | 2783 | 45 C |
| 1683 / 768 / 1600 | 47.9 | 42.3 | 40.9 | 27.1 | 0.5 % | 17.2 | 20.5 | 2574 | 45 C |
| 1683 / 844.8 / 1600 | 47.6 | 40.9 | 40.1 | 27.4 | 0.5 % | 17.4 | 20.0 | 2683 | 45 C |
| 1785 / 844.8 / 1600 | 48.9 | 42.3 | 41.3 | 28.1 | 0.4 % | 17.1 | 20.0 | 2609 | 45 C |
| 1785 / 921.6 / 1600 | 49.3 | 42.5 | 41.4 | 28.0 | 0.4 % | 17.3 | 19.7 | 2575 | 46 C |
| 1887 / 921.6 / 1600 | 49.6 | 43.9 | 41.8 | 28.1 | 0.5 % | 16.4 | 19.6 | 2659 | 46 C |
| 1887 / 921.6 / 1866 | 52.9 | 47.1 | 45.1 | 30.3 | 0.4 % | 16.6 | 18.1 | 2727 | 47 C |
| 1887 / 998.4 / 1866 | 54.5 | 46.1 | 44.9 | 32.3 | 0.3 % | 15.0 | 17.2 | 2558 | 48 C |
| 1963.5 / 998.4 / 1866 | 54.6 | 45.9 | 45.0 | 31.5 | 0.3 % | 15.5 | 17.4 | 2602 | 48 C |
| 1963.5 / 998.4 / 1996 | 56.6 | 50.1 | 48.9 | 35.1 | 0.2 % | 15.0 | 16.7 | 2603 | 48 C |
| 1963.5 / 1075.2 / 1996 | 55.4 | 47.9 | 47.3 | 34.1 | 0.2 % | 14.9 | 16.3 | 2699 | 49 C |
| 2091 / 1075.2 / 1996 | 58.0 | 49.9 | 49.9 | 39.3 | 0.1 % | 13.2 | 16.1 | 2488 | 50 C |
| 2193 / 1075.2 / 1996 | 56.1 | 50.6 | 49.2 | 35.4 | 0.2 % | 14.7 | 16.5 | 2724 | 50 C |
| 2193 / 1075.2 / 2133 | 57.5 | 51.8 | 51.1 | 36.1 | 0.2 % | 15.1 | 15.9 | 2805 | 51 C |
| 2193 / 1152 / 2133 | 57.3 | 51.4 | 49.9 | 37.5 | 0.1 % | 14.8 | 15.7 | 2851 | 53 C |
| 2295 / 1152 / 2133 | 57.6 | 53.7 | 51.7 | 37.4 | 0.1 % | 14.5 | 15.4 | 2759 | 54 C |
| 2397 / 1152 / 2133 | 57.9 | 54.3 | 53.2 | 38.6 | 0.1 % | 14.4 | 15.6 | 2851 | 56 C |
| 2397 / 1152 / 2366 | 59.0 | 56.2 | 54.4 | 44.9 | 0.0 % | 13.3 | 14.5 | 2724 | 57 C |

How it was taken: a race runs from its first 2 s report with over 3,300 draws a frame to the one that falls under 1,100, and only
its first 118 s count, the shortest race's length. Average, first and lowest 10 s come from the renderer's 2 s reports (`hooks in 2 s`,
swaps); the 1 % low and the frames over 33.3 ms from the frame time bins of the 10 s reports inside that window. The profiler's
clock runs 18 s short over the session and was scaled to the log's.

- In the first race the game menu was open about 25 s in, where motion blur was turned off.
- One race a step: 2091 MHz came out above 2193 MHz (58.0 against 56.1) with 9 % fewer draws a frame in that race, so
  1-2 fps between two rows is within the noise.
- **RAM alone**: 1331 → 1600 +5.1 fps (GPU 24.4 → 21.5 ms), 1600 → 1866 +3.3, 1866 → 1996 +2.0, 1996 → 2133 +1.4,
  2133 → 2366 +1.1 (into the cap). At RAM 1331, GPU 460.8 → 691.2 MHz (+50 %) takes only 13 % off the GPU's time: there it waits
  for the memory. The first renderer's note above (GPU time follows the GPU clock, not the memory's) does not hold for this one.
- **CPU alone**, 1020 → 1326 at GPU 460.8: +2.1 fps on average, +5.4 in the first 10 s.
- **GPU alone**, 307.2 → 384 → 460.8 at CPU 1020: 27.1 → 32.3 → 33.7; the first 10 s stay at 28.4, which is the CPU's limit.
- For the cap at 30: frames over 33.3 ms are 20 % at 1020 / 460.8 / 1331, 6 % at CPU 1326, under 1 % from RAM 1600.
- The SoC reached 57 C at the most (the last step).
