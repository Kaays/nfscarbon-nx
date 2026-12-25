// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: the ring, the fences, InsertCallback and Swap of Carbon's D3D, for the deko3d renderer at Direct3D
// level. Based on nfsmw-nx's src/nfsmw_motor/anillo.cpp (StevensND, GPL-3.0), at Carbon's addresses and offsets.
//
// The ring is not rewound by hand: Carbon's own manager goes round it, and its waits only look at the two words of the
// completion block fb = [dev+0x2A10]: [fb+0] the last completed fence and [fb+4] the ring position with its
// generation. So:
//   1. RingSubmit 826DB3D0, where the D3D hands the ring to the hardware, does nothing: nobody reads the ring.
//   2. After Fence 826DB748: [fb+4] at once (the ring's inline vertices, Begin*Vertices', are copied first:
//      FlushDeferredVertices) and [fb+0] = the fence when the render thread has read the earlier work
//      (render_thread::QueueFenceCompletion): the game reuses vertices and memory by fence.
//   3. InsertCallback 826DC320: the packet is written (into the unread ring) and fn(ctx) is queued for when the render
//      thread gets there (guest/callbacks.h), except EndTiling's worker callback, which only takes deferred tiling
//      blocks the GPU would replay (nobody replays them: the renderer draws the scene once).
//   4. CBlocker_Check 826E0250, the step of every wait of the D3D: WaitStep, below.
//   5. Swap 826E3A28: the original (counts, fences, VdSwap's packets), then the frame to the render thread, which
//      presents it.
//   6. SyncToPresentationInterval 826E3510: the game's thread waits for the vblanks the GPU would have waited for,
//      then runs the presentation callback the GPU interrupt would have run (below).
// Still to do: Carbon's deferred tiling blocks (nfsmw-nx's 825AAC08), the game's gamma ramp.
#include <atomic>
#include <chrono>
#include <thread>

#include <rex/cvar.h>
#include <rex/frame_latency.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "carbon_d3d.h"
#include "renut_engine/display_sync.h"
#include "renut_engine/gpu/backend/memory_report.h"
#include "renut_engine/gpu/backend/queued.h"
#include "renut_engine/gpu/backend/render_thread.h"
#include "renut_engine/gpu/backend/video.h"
#include "renut_engine/gpu/banjo_renut_checks.h"
#include "renut_engine/gpu/guest/callbacks.h"
#include "renut_engine/gpu/guest/command_buffers.h"  // ReleaseSpareBuffersWhenHeapShort
#include "renut_engine/gpu/render/draw.h"
#include "renut_engine/gpu/render/pipeline.h"
#include "renut_engine/gpu/render/surfaces.h"
#include "renut_engine/gpu/render/textures.h"
#include "renut_engine/perf/frame_stats.h"

REXCVAR_DECLARE(int32_t, carbon_gpu_fps_cap);  // src/guest_gpu.cpp; nfscarbon.toml
extern std::atomic<int> g_renut_lsfg_hold_fps;  // carbon_d3d_compat.cpp

namespace nfscarbon::switch_port {
bool Deko3dRendererActive();  // src/nfscarbon_switch.cpp: always true (see there why it is still asked)
}  // namespace nfscarbon::switch_port

using namespace renut::gpu;

namespace nfscarbon::d3d {

bool Active() {
  static const bool on = nfscarbon::switch_port::Deko3dRendererActive();
  return on;
}

bool Ready() {
  auto &s = State();
  return s.host_ready && !s.shutting_down.load(std::memory_order_acquire);
}

namespace {
std::atomic<uint64_t> g_counts[size_t(Counter::kCount)];
std::atomic<int64_t> g_next_report_ns{0};
std::atomic<uint32_t> g_last_wait_caller{0}, g_last_wait_blocker{0};
std::atomic<u32> g_dev{0};
}  // namespace

void Count(Counter c) { g_counts[size_t(c)].fetch_add(1, std::memory_order_relaxed); }

void MaybeReport(u32 dev) {
  if (dev) g_dev.store(dev, std::memory_order_relaxed);
  const int64_t now = std::chrono::steady_clock::now().time_since_epoch().count();
  int64_t next = g_next_report_ns.load(std::memory_order_relaxed);
  if (now < next) return;
  if (!g_next_report_ns.compare_exchange_strong(next, now + 2'000'000'000LL)) return;
  uint64_t n[size_t(Counter::kCount)];
  for (size_t i = 0; i < size_t(Counter::kCount); ++i) n[i] = g_counts[i].exchange(0, std::memory_order_relaxed);
  Device d = DeviceAt(g_dev.load(std::memory_order_relaxed));
  u32 completed = 0, next_fence = 0, swaps = 0, flips = 0, vblanks = 0, last_flip = 0;
  if (d) {
    const u32 fb = d.W(kFenceCompletionBlock);
    if (const auto *p = fb ? GuestPtr<const be_u32>(fb) : nullptr) completed = *p;
    next_fence = d.W(kNextFence);
    swaps = d.W(0x3F38);
    flips = d.W(0x3F40);
    vblanks = d.W(0x3F2C);
    last_flip = d.W(0x3F34);
  }
  REXLOG_INFO("[deko3d_d3d] hooks in 2 s: fences {} callbacks {} waits {} (last from {:08X}, blocker {:08X}) syncs {} "
              "swaps {} draws {} clears {} resolves {} | fence completed {:08X} next {:08X} | swaps {} shown {} "
              "vblanks {} last shown at {}",
              n[0], n[1], n[2], g_last_wait_caller.load(std::memory_order_relaxed),
              g_last_wait_blocker.load(std::memory_order_relaxed), n[3], n[4], n[5], n[6], n[7], completed,
              next_fence, swaps, flips, vblanks, last_flip);
}

bool WaitStep(uint32_t caller, uint32_t blocker) {
  Count(Counter::kWait);
  g_last_wait_caller.store(caller, std::memory_order_relaxed);
  g_last_wait_blocker.store(blocker, std::memory_order_relaxed);
  MaybeReport(0);
  RunReadyCallbacks();
  const auto start = std::chrono::steady_clock::now();
  const bool keep = render_thread::WaitForFenceProgress(std::chrono::milliseconds(2));
  renut::frame_stats::OnGameThreadWait(
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
  // Without a render thread nothing would complete the fence: as the original's mode without hardware, it leaves.
  return keep;
}

namespace {
// EndTiling's callback (InsertCallback at 826F213C, lis/addi 0x8270/0x6208): it takes the deferred tiling blocks off
// for the GPU's replay.
constexpr u32 kTilingWorkerCallback = 0x82706208;

// SyncToPresentationInterval's interrupt (826DBF18 called at 826E3634 with r6 = 826E3378, r7 = its parameter).
constexpr u32 kPresentInterruptReturn = 0x826E3638;
constexpr u32 kPresentCallback = 0x826E3378;
// Device counters of the presentation (826E3278, the vblank interrupt, and 826E3378, the presentation callback):
constexpr u32 kVblankCount = 0x3F2C;    // raised by 826E3278 at every vblank
constexpr u32 kLastFlipVblank = 0x3F34;  // the vblank the last frame was (or will be) shown at; 826E3378 writes it
// The presentation callback's parameter, as SyncToPresentationInterval builds it: bits 0-7 the scan-line threshold
// (dev+0x2D34 >> 23), bits 8-11 the vblanks to wait (interval 0/1 -> 1, 2 -> 2, 4 -> 3, immediate -> 0), bits 12-31
// the front buffer's address for a flip by register (0: the GPU's wait is released instead).
thread_local u32 t_present_param = 0;
thread_local bool t_present_seen = false;

// The frame rate limit (carbon_gpu_fps_cap, read every frame): the game thread waits at Swap for its frame's time; a
// frame more than two periods late starts over from now without waiting. The guest's vblank runs at 1 kHz
// (src/guest_gpu.cpp), so without this the menus ran at 60 at every setting. The wait is counted as the frame
// limiter's (frame_stats source 3).
void LimitFrameRate() {
  int32_t cap = REXCVAR_GET(carbon_gpu_fps_cap);
  // Frame generation's own rate for the real frames (30, 25 or 20), when it runs and the cap is not lower.
  if (const int hold = g_renut_lsfg_hold_fps.load(std::memory_order_relaxed); hold > 0 && (cap <= 0 || cap > hold))
    cap = hold;
  static double next = 0.0;  // the game's one drawing thread
  if (cap <= 0) {
    next = 0.0;
    return;
  }
  using clock = std::chrono::steady_clock;
  const auto seconds = [] { return std::chrono::duration<double>(clock::now().time_since_epoch()).count(); };
  const double period = 1.0 / double(cap);
  const double t = seconds();
  if (next == 0.0 || t - next > period * 2.0)
    next = t;
  else
    next += period;
  if (t < next) {
    std::this_thread::sleep_for(std::chrono::duration<double>(next - t));
    renut::frame_stats::OnGameThreadWait((seconds() - t) * 1000.0, 3);
  }
}
}  // namespace

}  // namespace nfscarbon::d3d

using namespace nfscarbon::d3d;

extern "C" void __imp__sub_826DB3D0(PPCContext &__restrict ctx, uint8_t *base);
extern "C" void __imp__sub_826DB748(PPCContext &__restrict ctx, uint8_t *base);
extern "C" void __imp__sub_826DC320(PPCContext &__restrict ctx, uint8_t *base);
extern "C" void __imp__sub_826E3A28(PPCContext &__restrict ctx, uint8_t *base);
extern "C" void __imp__sub_826DBF18(PPCContext &__restrict ctx, uint8_t *base);
extern "C" void __imp__sub_826E3510(PPCContext &__restrict ctx, uint8_t *base);
extern "C" void sub_826E3378(PPCContext &__restrict ctx, uint8_t *base);

// RingSubmit(dev r3, ...) [826DB3D0]: hands the ring to the hardware. With this renderer, nothing: nobody reads it.
extern "C" REX_FUNC(sub_826DB3D0) {
  if (!Active()) {
    __imp__sub_826DB3D0(ctx, base);
    return;
  }
}

// u32 *Fence(dev r3, u32 *write r4) [826DB748]: writes the fence's packets (into the unread ring), keeps m_pRing and
// the ring's generation in dev+0x3298/0x329C, raises dev+0x2A1C by 2; returns r4 + 0x28.
extern "C" REX_FUNC(sub_826DB748) {
  const u32 dev = ctx.r3.u32;
  __imp__sub_826DB748(ctx, base);
  if (!Active()) return;
  Count(Counter::kFence);
  MaybeReport(dev);
  Device d = DeviceAt(dev);
  if (!d) return;
  // What the host still reads of this stretch's guest memory, before the game is told it can reuse it: the vertices
  // of Begin*Vertices (in the ring) and the fills of vertices and textures.
  FlushDeferredVertices(dev);
  banjo::renut_gpu::checks::QueueKickFlush();
  const u32 fb = d.W(kFenceCompletionBlock);
  if (!fb) return;
  const u32 fence = d.W(kNextFence) - 2;
  WriteGuest32(fb + 4, d.W(kKickRing) | (d.W(kKickGeneration) & 3));
  render_thread::QueueFenceCompletion(fb, fence, LastCallback());
  RunReadyCallbacks();
}

// void InsertCallback(dev r3, DWORD flags r4, void (*fn)(DWORD) r5, DWORD ctx r6) [826DC320]
extern "C" REX_FUNC(sub_826DC320) {
  const u32 fn = ctx.r5.u32, context = ctx.r6.u32;
  __imp__sub_826DC320(ctx, base);
  if (!Active()) return;
  Count(Counter::kInsertCallback);
  if (fn && fn != kTilingWorkerCallback) InsertCallback(fn, context);
}

// u32 *WriteInterrupt(dev r3, u32 *write r4, r5, void (*fn)(DWORD) r6, DWORD param r7) [826DBF18]: the interrupt
// packet InsertCallback and SyncToPresentationInterval leave in the ring. Only SyncToPresentationInterval's is kept
// here (its parameter is built inside it); InsertCallback's goes through its own hook.
extern "C" REX_FUNC(sub_826DBF18) {
  if (Active() && u32(ctx.lr) == kPresentInterruptReturn && ctx.r6.u32 == kPresentCallback) {
    t_present_param = ctx.r7.u32;
    t_present_seen = true;
  }
  __imp__sub_826DBF18(ctx, base);
}

// void SyncToPresentationInterval(dev r3, u32 front r4) [826E3510]: the game's pace. On the Xbox 360 the CPU does not
// wait here: the original leaves in the ring an interrupt whose callback 826E3378 shows the frame at the first vblank
// at least `interval` vblanks after the last one shown (dev+0x3F34 against the vblank count dev+0x3F2C, raised by the
// vblank interrupt 826E3278), and the GPU waits for it; the game waits for the GPU through its fences, and Swap waits
// while 15 frames are not shown yet (SwapCount dev+0x3F38 against the frames shown dev+0x3F40). Nobody reads the ring
// here, so (as nfsmw-nx's layer does for Most Wanted) the game's thread waits for those vblanks itself and then runs
// the callback, which notes the frame shown exactly as on the console. A limit of 100 ms in case the vblank stops.
extern "C" REX_FUNC(sub_826E3510) {
  if (!Active()) {
    __imp__sub_826E3510(ctx, base);
    return;
  }
  const u32 dev = ctx.r3.u32;
  Count(Counter::kSync);
  MaybeReport(dev);
  t_present_seen = false;
  __imp__sub_826E3510(ctx, base);
  Device d = DeviceAt(dev);
  if (!d || !t_present_seen) return;
  t_present_seen = false;
  const u32 param = t_present_param;
  const u32 vblanks = (param >> 8) & 0xF;
  if (vblanks) {
    const auto start = std::chrono::steady_clock::now();
    const auto limit = start + std::chrono::milliseconds(100);
    while (int32_t(d.W(kLastFlipVblank) + vblanks - d.W(kVblankCount)) > 0) {
      if (std::chrono::steady_clock::now() >= limit) break;
      std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
    renut::frame_stats::OnGameThreadWait(
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
  }
  ctx.r3.u64 = param;
  sub_826E3378(ctx, base);
}

// void Swap(dev r3, D3DTexture *pFrontBuffer r4, const D3DVIDEO_SCALER_PARAMETERS *r5) [826E3A28]
extern "C" REX_FUNC(sub_826E3A28) {
  if (!Active()) {
    __imp__sub_826E3A28(ctx, base);
    return;
  }
  Count(Counter::kSwap);
  MaybeReport(ctx.r3.u32);
  TraceSwap();
  LimitFrameRate();
  renut::frame_stats::OnGameFrame();
  rex::latency::NoteGuestSwap();
  const uint64_t swap = rex::latency::SwapCount();
  const u32 dev = ctx.r3.u32, front = ctx.r4.u32;
  FlushDeferredVertices(dev);
  SnapshotDeltasNewFrame();  // the next frame starts with a whole snapshot
  __imp__sub_826E3A28(ctx, base);
  if (!Ready()) return;
  render_thread::QueueFrame([front, swap] {
    PresentImage image;
    {
      std::unique_lock lock(State().mutex);
      image = FrontBufferImageLocked(front);
      static uint32_t swaps = 0;
      if (swaps++ % 600 < 10) {
        REXLOG_INFO("[deko3d_d3d] Swap {}: front buffer {:08X} -> {} ({}x{})", swaps - 1, front,
                    image.texture ? "image" : "NO IMAGE", image.width, image.height);
      }
      if (image.texture) State().last_front_buffer = front;
      LatchResolutionScaleLocked();
    }
    Video::NotePresentingSwap(swap);
    Video::Present(image.texture ? &image : nullptr);
    {
      std::unique_lock lock(State().mutex);
      SyncPipelineListLocked();
      // The frame's texture and stream-cache bookkeeping after the present (nfsmw-nx's port 161 default).
      AdvanceTextureFrameLocked();
      AdvanceStreamCacheFrameLocked();
    }
    MaybeReportMemory();
    ReleaseIdlePrebuiltPipelines();
    ReleaseSpareBuffersWhenHeapShort();
    rex::latency::NotePresented(swap);
    banjo::display_sync::NotePresented(swap);
  });
  RunReadyCallbacks();
}

// bool CBlocker_Check(blocker r3) [826E0250]: one step of every wait of the game's D3D (ring space, fences). The
// original spins, rereading the GPU's read pointer; nobody reads the ring here, so the step is WaitStep's.
extern "C" REX_FUNC(sub_826E0250) {
  ctx.r3.u64 = WaitStep(uint32_t(ctx.lr), ctx.r3.u32) ? 1 : 0;
}
