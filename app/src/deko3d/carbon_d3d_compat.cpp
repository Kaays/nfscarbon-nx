// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: what the deko3d renderer's engine (app/renut, from renut_nx_ultimate_base through nfsmw-nx) expects of
// the app and SDK that carry it and this port does not have. After nfsmw-nx's src/nfsmw_motor/compat_app.cpp
// (StevensND, GPL-3.0), which does the same for Most Wanted; the SDK functions are this SDK's equivalents of nfsmw-nx's
// (sdk/src/core/threading_switch.cpp, sdk/src/ui/switch_perf.cpp there), or nothing where this SDK has no such feature.
//
// Built only with the renderer (NFSCARBON_DEKO3D_LAYER). None of it runs with the current renderer.
#include <atomic>
#include <cstdint>
#include <string>

#include <rex/cvar.h>
#include <rex/logging.h>

#include "renut_engine/gpu/d3d/d3d.h"
#include "renut_engine/gpu/d3d/d3d_native.h"
#include "renut_engine/gpu/shaders/shader_cache.h"
#include "renut_engine/perf/frame_stats.h"
#include "cpu/banjo_enhancements.h"
#include "profiler/profiler.h"
#include "profiler/switch_cpu_profiler.h"

#if defined(__SWITCH__)
#include <switch.h>
#endif

// -------------------------------------------------------------------------------------------------------------------
// The keys of banjo-nx's native renderer the engine reads (banjo_renut_tuning.cpp), with nfsmw-nx's values (a game on
// the same engine and console; to be tuned for Carbon once the renderer runs).
// -------------------------------------------------------------------------------------------------------------------
REXCVAR_DEFINE_BOOL(banjo_gpu_blend_skip, true, "NFSCarbon/deko3d",
                    "Transparent pixels whose blend would leave an RGBA8 target unchanged are discarded before the "
                    "blend (the same image)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_gpu_tess_grid, true, "NFSCarbon/deko3d", "Tessellated patches drawn with indices")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
// false, as nfsmw-nx's (its GPU hung at the start of a race without robustness).
REXCVAR_DEFINE_BOOL(banjo_gpu_robustness_off, false, "NFSCarbon/deko3d", "Pipelines without buffer and image robustness")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_gpu_bool_spec, true, "NFSCarbon/deko3d",
                    "Pipelines specialised with the values of the boolean constants their shaders test")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(banjo_background_compile_core, 2, "NFSCarbon/deko3d",
                     "Core of the renderer's background compile threads (-1 = not pinned)")
    .range(-1, 3);
REXCVAR_DEFINE_BOOL(banjo_gpu_nvk_draw_contract, false, "NFSCarbon/deko3d", "NVK's per-draw contract (not used with deko3d)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(banjo_prewarm_threads, 1, "NFSCarbon/deko3d", "Threads that prewarm the pipeline list").range(1, 3);
REXCVAR_DEFINE_INT32(banjo_ring_core, 1, "NFSCarbon/deko3d", "Core of the renderer's render thread (-1 = not pinned)")
    .range(-1, 3);
REXCVAR_DEFINE_BOOL(masseffect_native_nvk_cbufs, false, "NFSCarbon/deko3d", "NVK patch (not used with deko3d)");
REXCVAR_DEFINE_BOOL(masseffect_native_nvk_dynamic, false, "NFSCarbon/deko3d", "NVK patch (not used with deko3d)");
REXCVAR_DEFINE_BOOL(masseffect_native_nvk_emission, false, "NFSCarbon/deko3d", "NVK patch (not used with deko3d)");
REXCVAR_DEFINE_INT32(masseffect_native_nvk_measure, 0, "NFSCarbon/deko3d", "NVK measurement (not used with deko3d)")
    .range(0, 4096);
REXCVAR_DEFINE_BOOL(masseffect_native_nvk_preload, false, "NFSCarbon/deko3d", "NVK patch (not used with deko3d)");
REXCVAR_DEFINE_BOOL(masseffect_native_set4_differences, false, "NFSCarbon/deko3d", "NVK patch (not used with deko3d)");
// The guest stack size the memory report multiplies by (nfsmw-nx's SDK has the key; this one sizes each stack from the
// thread's own request): 0, the report's figure only.
REXCVAR_DEFINE_INT32(switch_guest_stack_mb, 0, "NFSCarbon/deko3d",
                     "Guest stack size the renderer's memory report multiplies by (a figure only; 0 = not known)")
    .range(0, 64);

// -------------------------------------------------------------------------------------------------------------------
// The store cards (rex_card_groups): this SDK's generated code marks none, so the renderer compares every chunk it reads.
// -------------------------------------------------------------------------------------------------------------------
extern "C" const bool g_banjo_store_cards = false;
extern "C" const bool g_banjo_card_groups = false;

// -------------------------------------------------------------------------------------------------------------------
// The profiler and the enhancement switches of banjo-nx's app: nothing of them here.
// -------------------------------------------------------------------------------------------------------------------
namespace banjo::profiler {
void FrameBoundaryAtSwap() {}
void SetGpuFrameMs(double) {}
void RecordHostPresent() {}
void SetRenderThreadMs(double) {}
std::string ThreadCpuUsage() { return {}; }
ProcessCpuUsage QueryProcessCpuUsage() { return {}; }
}  // namespace banjo::profiler

namespace banjo {
// Every enhancement takes its own key (no master switches in this port).
bool EnhancementActive(EnhancementGroup, bool own_key) { return own_key; }
void CodegenChecksReport(int) {}
namespace hot {
void Report() {}
}  // namespace hot
}  // namespace banjo

namespace ssasr_alloc_census {
std::atomic<bool> g_on{false};
std::string Report(double) { return {}; }
}  // namespace ssasr_alloc_census

#if defined(__SWITCH__)
namespace os::switch_cpu_profiler {
// This SDK's own profiler (switch_perf.cpp) measures the threads; the renderer's thread figures stay at zero.
uint64_t TotalThreadTicks() { return 0; }
uint64_t CurrentThreadTicks() { return 0; }
uint32_t CurrentThreadHandle() { return 0; }
uint64_t ThreadTicksOfHandle(uint32_t) { return 0; }
}  // namespace os::switch_cpu_profiler
#endif

// The frame cap the display sync reads (katamari_keys.cpp in its app): none; the game sets its own pace.
int BlurFrameCapNow() { return 0; }

// -------------------------------------------------------------------------------------------------------------------
// What the engine's draw and queue read of the base's native D3D runtime (d3d_native_state.cpp, d3d/hooks/state.cpp),
// which this port does not build: Carbon's own D3D runs.
// -------------------------------------------------------------------------------------------------------------------
namespace renut::gpu::native {
// The touch slots of d3d_native.h (no native setters here: the devices go to the sinks), as nfsmw-nx's.
u32 TouchSlotSlow(u32 va) {
  u32 slot = 0;
  if (va) {
    for (u32 i = 1; i < kTouchSlots; ++i) {
      if (g_touch_va[i].load(std::memory_order_acquire) == va) {
        slot = i;
        break;
      }
    }
  }
  const u32 index = TouchMapIndex(va);
  if (!slot) slot = kTouchSlots + index % kTouchSinks;
  g_touch_map[index].store(uint64_t(va) << 32 | slot, std::memory_order_relaxed);
  return slot;
}
// The base's occlusion queries: Carbon's are never called (docs/deko3d-port.md); never open.
bool g_occlusion_query_open = false;
float g_occlusion_draw_ratio = 0.0f;
void OcclusionExcludeBeginLocked() {}
void OcclusionExcludeEndLocked() {}
}  // namespace renut::gpu::native

// -------------------------------------------------------------------------------------------------------------------
// The game shaders' table built into the NRO: tools/deko3d_game_shaders.sh's (NFSCARBON_GAME_SHADER_TABLE, made from
// the player's game data), otherwise empty, and then every game shader is reported missing. Their GLSL comes from
// deko3d_glsl.bin beside the NRO.
// -------------------------------------------------------------------------------------------------------------------
#if !defined(NFSCARBON_GAME_SHADER_TABLE)
ShaderCacheEntry g_shaderCacheEntries[1] = {};
const size_t g_shaderCacheEntryCount = 0;
ShaderVertexInput g_shaderVertexInputs[1] = {};
ShaderLiteral g_shaderLiterals[1] = {};
const uint32_t g_shaderCacheLayout = kShaderCacheLayout;
const uint8_t g_compressedSpirvCache[1] = {};
const size_t g_spirvCacheCompressedSize = 0;
const size_t g_spirvCacheDecompressedSize = 0;
#endif

// -------------------------------------------------------------------------------------------------------------------
// SDK functions of nfsmw-nx's SDK this one lacks.
// -------------------------------------------------------------------------------------------------------------------
extern "C" {
#if defined(__SWITCH__)
// The render thread's waits on a word (svcWaitForAddress / svcSignalToAddress), as nfsmw-nx's SDK.
bool RexSwitchWaitIfEqual(volatile uint32_t *word, uint32_t value, int64_t ns) {
  const Result rc = svcWaitForAddress((void *)word, ArbitrationType_WaitIfEqual, (s64)(s32)value, ns);
  return R_VALUE(rc) != KERNELRESULT(TimedOut);
}
void RexSwitchWakeAddress(volatile uint32_t *word, int32_t count) {
  svcSignalToAddress((void *)word, SignalType_Signal, 0, count);
}
// This SDK presents synchronously (no asynchronous present helper to quiesce) and keeps no hitch window.
void RexSwitchPerfPresentQuiesce(NWindow *) {}
#endif
void RexSwitchPerfHitch(uint64_t, uint64_t) {}
// No system core in this SDK: the caller keeps its thread where it is.
bool RexSwitchMoveCurrentThreadToSystemCore(int) { return false; }
// Diagnostics of nfsmw-nx's SDK (guest memory latency, the speculative-load self-test, the first-touch commit rule).
void RexGmLatencyTest(void (*)(const char *)) {}
uint32_t RexSpecLoadSelfTest(void) { return 0; }
uint32_t g_rex_commit_first_touch = 0;
// plume's deko3d back end hands its log to nfsmw-nx's SDK through this pointer (that SDK reports nvdrv retries with it);
// this SDK has no such report, so nobody calls it.
void (*RexSwitchNvRetryLogHook)(const char *line) = nullptr;
}  // extern "C"
