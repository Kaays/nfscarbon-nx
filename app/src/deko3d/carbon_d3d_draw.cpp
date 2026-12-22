// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: the draws, clears, resolves and tiling of Carbon's D3D, for the deko3d renderer at Direct3D level.
// Based on nfsmw-nx's src/nfsmw_motor/dibujos.cpp and borrados.cpp (StevensND, GPL-3.0), at Carbon's addresses.
//
// First version (docs/deko3d-port.md, "Carbon's layer"): every original runs as it is, into the ring nobody reads, so
// the device is exactly as Carbon's D3D leaves it; the hook queues the host's work with the device's snapshot.
//   - DrawIndexedVertices 826DF0E8 (dev r3, -, -, start index r6, count r7) and DrawVertices 826DECF8 (dev r3,
//     primitive r4, start vertex r5, count r6): Carbon's FlushState is inlined in each (m_Pending[0..4] at +0x00..+0x20)
//     and clears the masks; they are read before, so the queue knows which constant groups the draw uploaded
//     (NoteFlushedConstantGroups) and which tags it cleaned (NoteFlushedTags). DrawIndexedVertices always draws a
//     triangle list with VGT_INDX_OFFSET 0 from the index buffer at dev+0x2F7C (read in its DRAW_INDX: initiator
//     count << 16 | 4, | 0x800 for 32-bit indices; r4 and r5 unused), as Most Wanted's.
//   - BeginVertices 826DE220 (dev r3, primitive r4, count r5, stride r6): the original reserves the vertices in the
//     ring and returns the pointer; the game writes them afterwards. The draw is queued with the snapshot taken now and
//     the vertices copied at the device's next hook (FlushDeferredVertices). 826DE6C8 is DrawVerticesUP (BeginVertices,
//     memcpy, the ring's end): it goes through here.
//   - ClearF 826F3EB0 (dev r3, flags r4, rect r5, color r6, Z f1, stencil r8): the clear. Carbon's Resolve clears by
//     itself (it does not call ClearF), so every ClearF is queued.
//   - Resolve 826F4860 (dev r3, flags r4, rect r5, dest texture r6, dest point r7, level r8, slice r9, clear color r10,
//     Z f1, stencil = argument 9 on the stack): the copy and its clear.
//   - BeginTiling 826F19A8 (dev r3, flags r4, count r5, rects r6) / EndTiling 826F1F08: the host has no EDRAM; the
//     targets cover every tile and the scene is drawn once. EndTiling's resolves by tile go through Resolve's hook.
//   - 827063D0 (dev r3, ...): hands the deferred tiling blocks (dev+0x32A0 / 0x32B4 / 0x32C8 / 0x32DC lists) to a
//     worker thread that a GPU interrupt wakes (callback 82706208), and raises the blocks in flight, dev+0x2A78
//     (826DB9C8 with r7 = 1), which only that worker lowers. Nobody replays them here (the scene is drawn once) and no
//     interrupt wakes the worker, so the count never went down and BlockUntilIdle 826DC188, which spins while it is not
//     zero, held the game's thread at 100 % after its first frame (2026-12-21, the stack profile: sub_826DBFC0 of the
//     collector's edition). As nfsmw-nx does at 825AAC08: the count is left as it was.
#include <algorithm>
#include <atomic>
#include <bit>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "carbon_d3d.h"
#include "renut_engine/gpu/backend/queued.h"
#include "renut_engine/gpu/backend/render_thread.h"
#include "renut_engine/gpu/banjo_renut_tuning.h"
#include "renut_engine/gpu/render/draw.h"
#include "renut_engine/gpu/render/surfaces.h"

using namespace renut::gpu;

REXCVAR_DEFINE_BOOL(nfscarbon_deko3d_copy_indices, true, "NFSCarbon/deko3d",
                    "deko3d renderer: each indexed draw's indices are copied when the game calls it. false: the render "
                    "thread finds and reads them later, which drew torn meshes in races")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

// The game's Options > Video rows (src/options_menu_hook.cpp), defined with the renderer they were made for.
REXCVAR_DECLARE(bool, carbon_gpu_motion_blur);
REXCVAR_DECLARE(int32_t, carbon_gpu_max_anisotropy);

namespace nfscarbon::d3d {
namespace {

// The pixel shaders the game has made (NotePixelShader), for the traced frames' names.
std::mutex g_pixel_shaders_mutex;
std::unordered_map<u32, u64> g_pixel_shaders;

// The speed blur (Options > Video > Motion Blur): a full-screen blend at the end of the bloom chain, colour = sharp +
// (blurred - sharp) * c0.x * alpha, c0.x the amount the game sets each frame. With the option off its draw is queued
// with c0.x = 0, so the sharp frame goes through; the chain itself still runs, as the pause screen and the cutscenes in
// races read it (as the other renderer does, renderer.cpp kSpeedBlurBlendPs, the same shader's microcode).
constexpr u64 kSpeedBlurBlend = 0x3B8A8C3126B9085Cull;
constexpr u32 kPixelShader = 0x307C, kPixelConstants = 0x1700;  // d3d_carbon.h
constexpr u32 kSpeedBlurObjects = 4;
std::atomic<u32> g_speed_blur[kSpeedBlurObjects] = {};  // the objects with that shader
std::atomic<bool> g_speed_blur_known{false};

// Around a draw's QueueDraw / QueueDeferredDraw (both take the device's constants before they return): c0.x is 0 for a
// speed blur's draw with the option off, and the game's again after it.
class SpeedBlurOff {
 public:
  explicit SpeedBlurOff(const Device &d) {
    if (!g_speed_blur_known.load(std::memory_order_relaxed)) return;
    const u32 ps = d.W(kPixelShader);
    bool blur = false;
    for (const auto &object : g_speed_blur) blur |= ps != 0 && object.load(std::memory_order_relaxed) == ps;
    if (!blur || REXCVAR_GET(carbon_gpu_motion_blur)) return;
    word_ = reinterpret_cast<be_u32 *>(d.bytes + kPixelConstants);
    amount_ = *word_;
    Set(0);
    static bool noted = false;
    if (!noted) {
      noted = true;
      REXLOG_INFO("[deko3d_d3d] motion blur off: the speed blur's blend is drawn with amount 0 (the game's was {:.3f})",
                  std::bit_cast<float>(amount_));
    }
  }
  ~SpeedBlurOff() {
    if (word_) Set(amount_);
  }
  SpeedBlurOff(const SpeedBlurOff &) = delete;
  SpeedBlurOff &operator=(const SpeedBlurOff &) = delete;

 private:
  void Set(u32 value) {
    *word_ = value;
    NoteFlushedConstantGroups(0, u64(1) << 63);  // pixel constants c0-c3: compared by the next capture
  }
  be_u32 *word_ = nullptr;
  u32 amount_ = 0;
};

constexpr u32 kIndexBuffer = 0x2F7C;  // the bound index buffer (d3d_carbon.h)
constexpr u32 kTriangleList = 4;
constexpr u32 kMaxTiles = 15;  // the device keeps 15 tile rectangles (0x30B8..0x31A8)

struct PendingMasks {
  u64 vs, ps, w2, w3, w4;
};

PendingMasks ReadMasks(const Device &d) {
  return {d.Q(0x00), d.Q(0x08), d.Q(0x10), d.Q(0x18), d.Q(0x20)};
}

// What the inlined FlushState cleaned (it clears only what was set, so the masks before are what it flushed).
void NoteFlushed(const PendingMasks &before) {
  NoteFlushedConstantGroups(before.vs, before.ps);
  NoteFlushedTags(before.w2, before.w3, before.w4);
}

u32 L32(u32 va) {
  const auto *p = va ? GuestPtr<const be_u32>(va) : nullptr;
  return p ? u32(*p) : 0;
}

bool ReadRect(u32 va, ClearRect &rect) {
  const auto *p = va ? GuestPtr<const be_u32>(va) : nullptr;
  if (!p) return false;
  rect = {i32(u32(p[0])), i32(u32(p[1])), i32(u32(p[2])), i32(u32(p[3]))};
  return true;
}

bool ReadVector4(u32 va, float out[4]) {
  const auto *p = va ? GuestPtr<const be_u32>(va) : nullptr;
  if (!p) return false;
  for (int i = 0; i < 4; ++i) {
    const u32 bits = p[i];
    std::memcpy(&out[i], &bits, 4);
  }
  return true;
}

// Argument n (from 0) passed on the stack: r1 + 0x54 + (n - 8) * 8 (rex/ppc/function.h's convention).
u32 StackArgument(const PPCContext &ctx, u32 n) {
  return L32(ctx.r1.u32 + 0x54 + (n - 8) * 8);
}

// The tiling BeginTiling is opening, on its thread, while the original runs (ClearF's hook): the whole scene's size.
thread_local u32 t_tiling_width = 0, t_tiling_height = 0;

// A few race frames' passes in the log ([deko3d_frame]): the targets with their EDRAM tiles, the draws, the clears, the
// resolves and the tilings in order. Taken by themselves (kTraceFrames frames of more than kTraceDraws draws, one every
// kTraceEvery), read from the game's drawing thread only. This is how a pass that leaves something for the next one is
// found without the game's files.
constexpr u32 kTraceFrames = 3, kTraceDraws = 1500, kTraceEvery = 400, kTraceShaders = 8;
struct FrameTrace {
  bool on = false;
  u32 taken = 0, wait = 0, frame_draws = 0;
  u32 targets[5] = {};  // colours 0-3, depth
  u32 draws = 0, depth_writes = 0, depth_tests = 0, triangles = 0;
  std::vector<u32> shaders;  // the pass's last draws' pixel shaders: a composite is the end of its pass
  std::string text;
};
FrameTrace g_trace;

std::string SurfaceText(u32 va) {
  const auto *surface = va ? GuestPtr<const u8>(va) : nullptr;
  if (!surface) return "-";
  renut::gpu::d3d::SurfaceDesc desc;
  std::memcpy(&desc, surface + sizeof(renut::gpu::d3d::Resource), sizeof(desc));
  return fmt::format("{:08X}({}x{} pitch {} tile {} ms {} fmt {})", va, renut::gpu::d3d::SurfaceWidth(desc.Size),
                     renut::gpu::d3d::SurfaceHeight(desc.Size), u32(desc.SurfaceInfo) & 0x3FFF,
                     u32(desc.ColorInfo) & 0xFFF, (u32(desc.SurfaceInfo) >> 16) & 3, u32(desc.Format) & 0x3F);
}

void TracePassEnd() {
  FrameTrace &t = g_trace;
  if (t.draws) {
    t.text += fmt::format("\n  {} draws, {} triangles or so ({} test depth, {} write it) into c {} {} d {}", t.draws,
                          t.triangles, t.depth_tests, t.depth_writes, SurfaceText(t.targets[0]),
                          t.targets[1] ? SurfaceText(t.targets[1]) : std::string(), SurfaceText(t.targets[4]));
    t.text += t.shaders.size() < t.draws ? "\n    last pixel shaders" : "\n    pixel shaders";
    std::lock_guard lock(g_pixel_shaders_mutex);
    for (const u32 va : t.shaders) {
      auto it = g_pixel_shaders.find(va);
      t.text += it != g_pixel_shaders.end() ? fmt::format(" {:016X}", it->second) : fmt::format(" ({:08X})", va);
    }
  }
  t.shaders.clear();
  t.draws = t.depth_writes = t.depth_tests = t.triangles = 0;
}

void TraceTargets(const Device &d) {
  u32 now[5];
  for (u32 i = 0; i < 4; ++i) now[i] = d.W(renut::gpu::d3d::kDeviceOffsetRenderTargets + i * 4);
  now[4] = d.W(renut::gpu::d3d::kDeviceOffsetDepthStencil);
  if (std::memcmp(now, g_trace.targets, sizeof(now)) == 0) return;
  TracePassEnd();
  std::memcpy(g_trace.targets, now, sizeof(now));
}

void TraceDraw(const Device &d, u32 count) {
  FrameTrace &t = g_trace;
  ++t.frame_draws;
  if (!t.on) [[likely]] return;
  TraceTargets(d);
  const auto *device = reinterpret_cast<const renut::gpu::d3d::Device *>(d.bytes);
  const u32 dc = u32(device->m_ControlPacket.DepthControl);
  ++t.draws;
  if (t.shaders.size() >= kTraceShaders) t.shaders.erase(t.shaders.begin());
  t.shaders.push_back(d.W(kPixelShader));
  t.triangles += count / 3;
  t.depth_tests += (dc & 2) != 0;
  t.depth_writes += (dc & 6) == 6;
}

void TraceEvent(const Device &d, const std::string &what) {
  if (!g_trace.on) return;
  TraceTargets(d);
  TracePassEnd();
  g_trace.text += "\n  " + what;
}

// Points an indexed draw at its indices in guest memory for QueueDraw to copy now; returns their bytes (0: left to the
// render thread, as before). Without it races drew torn cars and roads (2026-12-21/22): meshes with other lists' indices
// (corners past the mesh's vertices fall on its origin), right again standing still. The Xbox 360's GPU takes a draw's
// index address from its packet, written at the call; the engine reads the index buffer's header on the render thread, up
// to a frame later, while Carbon's race prepares its next frame on another thread. The lists' own bytes do not change
// in between (0 of 3.2 million, the first run with the copy); whether the header does is counted ([deko3d_late]).
u32 IndicesAtTheCall(const Device &d, DrawCall &call) {
  static const bool on = REXCVAR_GET(nfscarbon_deko3d_copy_indices);
  if (!on) return 0;
  const auto *ib = GuestPtr<const renut::gpu::d3d::IndexBuffer>(d.W(kIndexBuffer));
  if (!ib) return 0;
  const u32 common = ib->resource.Common;
  const bool wide = (common & renut::gpu::d3d::kIndexBufferCommon32Bit) != 0;
  // The copy is read as an immediate draw's: 8-in-16 (8-in-32 for 32-bit indices), as every index buffer seen is.
  if (renut::gpu::d3d::IndexBufferEndian(common) != (wide ? 2u : 1u)) return 0;
  const u32 address = u32(ib->Address);
  // As the engine reads it (render/draw.cpp, AddressPtr): a physical address, or the game's.
  const u8 *data = !address ? nullptr : address < 0x20000000u ? GuestPhysicalPtr<const u8>(address) : GuestPtr<const u8>(address);
  if (!data || call.count > (1u << 22)) return 0;
  const u32 size = wide ? 4 : 2;
  call.up_indices = data + size_t(call.start_index) * size;
  call.up_indices_32 = wide;
  call.start_index = 0;
  static u32 turn = 0;
  if ((++turn & 15) == 0) {
    call.guest_index_buffer = d.W(kIndexBuffer);
    call.guest_index_address = address;
  }
  return call.count * size;
}

}  // namespace

void TraceSwap() {
  FrameTrace &t = g_trace;
  if (t.on) {
    TracePassEnd();
    t.text += "\n";
    REXLOG_INFO("[deko3d_frame] a race frame's passes ({} of {}), {} draws:{}", t.taken, kTraceFrames, t.frame_draws,
                t.text);
    t.text.clear();
    t.on = false;
  } else if (t.wait) {
    --t.wait;
  } else if (t.taken < kTraceFrames && t.frame_draws > kTraceDraws) {
    t.on = true;
    ++t.taken;
    t.wait = kTraceEvery;
    std::memset(t.targets, 0xFF, sizeof(t.targets));
  }
  t.frame_draws = 0;
}

void NotePixelShader(u32 object, u64 hash) {
  {
    std::lock_guard lock(g_pixel_shaders_mutex);
    g_pixel_shaders[object] = hash;
  }
  // The object's memory may have been another shader's.
  for (auto &slot : g_speed_blur) {
    u32 same = object;
    slot.compare_exchange_strong(same, 0);
  }
  if (hash != kSpeedBlurBlend) return;
  for (auto &slot : g_speed_blur) {
    u32 empty = 0;
    if (slot.compare_exchange_strong(empty, object)) break;
  }
  g_speed_blur_known.store(true);
}

void ApplyVideoOptions() {
  // Anisotropic Filtering: "Off" is the game's own request, the others at least that much on every mipmapped texture.
  static int32_t anisotropy = -1;
  const int32_t now = REXCVAR_GET(carbon_gpu_max_anisotropy);
  if (now == anisotropy) [[likely]] return;
  anisotropy = now;
  const std::string value = now >= 16 ? "16x" : now >= 8 ? "8x" : now >= 4 ? "4x" : now >= 2 ? "2x" : "Game";
  // On the render thread, which reads it (graphics_options.cpp latches it once a frame).
  render_thread::Queue([value] { rex::cvar::SetFlagByName("renut_anisotropic_filtering", value); });
  REXLOG_INFO("[deko3d_d3d] anisotropic filtering: {}", value);
}
}  // namespace nfscarbon::d3d

using namespace nfscarbon::d3d;

extern "C" void __imp__sub_826DF0E8(PPCContext &__restrict ctx, uint8_t *base);
extern "C" void __imp__sub_826DECF8(PPCContext &__restrict ctx, uint8_t *base);
extern "C" void __imp__sub_826DE220(PPCContext &__restrict ctx, uint8_t *base);
extern "C" void __imp__sub_826F3EB0(PPCContext &__restrict ctx, uint8_t *base);
extern "C" void __imp__sub_826F4860(PPCContext &__restrict ctx, uint8_t *base);
extern "C" void __imp__sub_826F19A8(PPCContext &__restrict ctx, uint8_t *base);
extern "C" void __imp__sub_826F1F08(PPCContext &__restrict ctx, uint8_t *base);
extern "C" void __imp__sub_827063D0(PPCContext &__restrict ctx, uint8_t *base);

// void DrawIndexedVertices(dev r3, -, -, UINT StartIndex r6, UINT IndexCount r7) [826DF0E8]
extern "C" REX_FUNC(sub_826DF0E8) {
  if (!Active()) {
    __imp__sub_826DF0E8(ctx, base);
    return;
  }
  const u32 dev = ctx.r3.u32, start = ctx.r6.u32, count = ctx.r7.u32;
  Device d = DeviceAt(dev);
  if (!d) {
    __imp__sub_826DF0E8(ctx, base);
    return;
  }
  Count(Counter::kDraw);
  const PendingMasks before = ReadMasks(d);
  __imp__sub_826DF0E8(ctx, base);
  NoteFlushed(before);
  if (!Ready() || !count || !d.W(kIndexBuffer)) return;
  DrawCall call;
  call.primitive = kTriangleList;
  call.indexed = true;
  call.base_vertex = 0;
  call.start_index = start;
  call.count = count;
  TraceDraw(d, count);
  const u32 index_bytes = IndicesAtTheCall(d, call);
  const SpeedBlurOff blur(d);
  QueueDraw(dev, call, 0, index_bytes);
}

// void DrawVertices(dev r3, D3DPRIMITIVETYPE r4, UINT StartVertex r5, UINT VertexCount r6) [826DECF8]
extern "C" REX_FUNC(sub_826DECF8) {
  if (!Active()) {
    __imp__sub_826DECF8(ctx, base);
    return;
  }
  const u32 dev = ctx.r3.u32, primitive = ctx.r4.u32, start = ctx.r5.u32, count = ctx.r6.u32;
  Device d = DeviceAt(dev);
  if (!d) {
    __imp__sub_826DECF8(ctx, base);
    return;
  }
  Count(Counter::kDraw);
  const PendingMasks before = ReadMasks(d);
  __imp__sub_826DECF8(ctx, base);
  NoteFlushed(before);
  if (!Ready() || !count) return;
  DrawCall call;
  call.primitive = primitive & 0x3F;
  call.start_vertex = start;
  call.count = count;
  TraceDraw(d, count);
  const SpeedBlurOff blur(d);
  QueueDraw(dev, call, 0, 0);
}

// void *BeginVertices(dev r3, D3DPRIMITIVETYPE r4, UINT VertexCount r5, UINT VertexStreamZeroStride r6) [826DE220]
extern "C" REX_FUNC(sub_826DE220) {
  if (!Active()) {
    __imp__sub_826DE220(ctx, base);
    return;
  }
  const u32 dev = ctx.r3.u32, primitive = ctx.r4.u32, count = ctx.r5.u32, stride = ctx.r6.u32;
  // The previous one, if the game has called nothing of the device since, has its vertices written.
  FlushDeferredVertices(dev);
  Device d = DeviceAt(dev);
  const PendingMasks before = d ? ReadMasks(d) : PendingMasks{};
  __imp__sub_826DE220(ctx, base);
  if (d) NoteFlushed(before);
  const u32 data = ctx.r3.u32;
  const u64 bytes = u64(count) * stride;
  if (!data || !bytes || bytes > (1u << 24) || !Ready()) return;
  const u8 *p = GuestPtr<const u8>(data);
  DrawCall call;
  call.primitive = primitive & 0x3F;
  call.count = count;
  call.up_vertices = p;
  call.up_stride = stride;
  call.up_vertex_count = count;
  if (d) TraceDraw(d, count);
  std::optional<SpeedBlurOff> blur;
  if (d) blur.emplace(d);
  QueueDeferredDraw(dev, call, p, u32(bytes));
}

// void ClearF(dev r3, DWORD Flags r4, const D3DRECT *pRect r5, const D3DVECTOR4 *pColor r6, float Z f1,
//             DWORD Stencil r8) [826F3EB0]. Flags: 0x1-0x8 targets 0-3, 0x10 Z, 0x20 stencil.
extern "C" REX_FUNC(sub_826F3EB0) {
  if (Active()) Count(Counter::kClear);
  if (Active() && Ready()) {
    ClearRect rect;
    const bool with_rect = ReadRect(ctx.r5.u32, rect);
    float color[4] = {0, 0, 0, 0};  // without pColor: (0,0,0,0)
    ReadVector4(ctx.r6.u32, color);
    // BeginTiling clears one tile's size, its first tile: on the Xbox 360 the others are cleared in the same EDRAM by the
    // resolve of the tile before (EndTiling adds the clear flags itself). Here every tile has its own rows and the scene
    // is drawn once, so what a pass between two tilings left in the other rows (depth above all) would stay under it:
    // the whole scene is cleared at its start, as each of its tiles is on the console.
    if (with_rect && t_tiling_height && rect.x1 == 0 && rect.y1 == 0) {
      rect.x2 = std::max(rect.x2, i32(t_tiling_width));
      rect.y2 = std::max(rect.y2, i32(t_tiling_height));
    }
    if (g_trace.on) [[unlikely]] {
      if (Device d = DeviceAt(ctx.r3.u32))
        TraceEvent(d, fmt::format("CLEAR {:X} {} z {} viewport {} {} {} {}: c {} d {}", ctx.r4.u32,
                                  with_rect ? fmt::format("({},{})-({},{})", rect.x1, rect.y1, rect.x2, rect.y2)
                                            : std::string("no rect"),
                                  ctx.f1.f64, d.F(renut::gpu::d3d::kDeviceOffsetViewport),
                                  d.F(renut::gpu::d3d::kDeviceOffsetViewport + 4),
                                  d.F(renut::gpu::d3d::kDeviceOffsetViewport + 8),
                                  d.F(renut::gpu::d3d::kDeviceOffsetViewport + 12),
                                  SurfaceText(d.W(renut::gpu::d3d::kDeviceOffsetRenderTargets)),
                                  SurfaceText(d.W(renut::gpu::d3d::kDeviceOffsetDepthStencil))));
    }
    QueueClear(ctx.r3.u32, ctx.r4.u32, with_rect ? &rect : nullptr, color, float(ctx.f1.f64), ctx.r8.u32);
  }
  __imp__sub_826F3EB0(ctx, base);
}

// HRESULT Resolve(dev r3, Flags r4, const D3DRECT *pSourceRect r5, D3DBaseTexture *pDestTexture r6,
//     const D3DPOINT *pDestPoint r7, DestLevel r8, DestSliceOrFace r9, const D3DVECTOR4 *pClearColor r10,
//     float ClearZ f1 (its slot: argument 8), DWORD ClearStencil (argument 9), pParameters (argument 10)) [826F4860]
extern "C" REX_FUNC(sub_826F4860) {
  if (Active()) Count(Counter::kResolve);
  if (Active() && Ready()) {
    ClearRect rect;
    const bool with_rect = ReadRect(ctx.r5.u32, rect);
    i32 x = 0, y = 0;
    if (const auto *p = ctx.r7.u32 ? GuestPtr<const be_u32>(ctx.r7.u32) : nullptr) {
      x = i32(u32(p[0]));
      y = i32(u32(p[1]));
    }
    float color[4] = {0, 0, 0, 0};
    const bool with_color = ReadVector4(ctx.r10.u32, color);
    if (g_trace.on) [[unlikely]] {
      if (Device d = DeviceAt(ctx.r3.u32))
        TraceEvent(d, fmt::format("RESOLVE {:X} {} to {:08X} at {},{} level {} slice {}", ctx.r4.u32,
                                  with_rect ? fmt::format("({},{})-({},{})", rect.x1, rect.y1, rect.x2, rect.y2)
                                            : std::string("no rect"),
                                  ctx.r6.u32, x, y, ctx.r8.u32, ctx.r9.u32));
    }
    QueueResolve(ctx.r3.u32, ctx.r4.u32, with_rect ? &rect : nullptr, ctx.r6.u32, x, y, ctx.r8.u32, ctx.r9.u32,
                 with_color ? color : nullptr, float(ctx.f1.f64), StackArgument(ctx, 9));
  }
  __imp__sub_826F4860(ctx, base);
}

// void BeginTiling(dev r3, DWORD Flags r4, DWORD Count r5, const D3DRECT *pTileRects r6, ...) [826F19A8]
extern "C" REX_FUNC(sub_826F19A8) {
  if (!Active()) {
    __imp__sub_826F19A8(ctx, base);
    return;
  }
  const u32 dev = ctx.r3.u32;
  std::vector<ClearRect> tiles;
  const u32 count = std::min(ctx.r5.u32, kMaxTiles);
  for (u32 i = 0; i < count; ++i) {
    ClearRect rect;
    if (!ReadRect(ctx.r6.u32 + i * 16, rect)) break;
    // Only ordered, non-negative, screen-sized rectangles (a negative corner taken to u32 would make huge surfaces).
    constexpr i32 kMaxSide = 8192;
    if (rect.x1 < 0 || rect.y1 < 0 || rect.x2 <= rect.x1 || rect.y2 <= rect.y1 || rect.x2 > kMaxSide ||
        rect.y2 > kMaxSide) {
      static std::atomic<uint32_t> noted{0};
      if (noted.fetch_add(1) < 8)
        REXLOG_WARN("[deko3d_d3d] BeginTiling: tile {} dropped ({},{})-({},{})", i, rect.x1, rect.y1, rect.x2,
                    rect.y2);
      continue;
    }
    tiles.push_back(rect);
  }
  FlushDeferredVertices(dev);
  u32 width = 0, height = 0;
  for (const ClearRect &r : tiles) {
    width = std::max(width, u32(r.x2));
    height = std::max(height, u32(r.y2));
  }
  // Before the original: its clear of the whole tiling already goes against the full-size targets.
  render_thread::Queue([tiles, width, height] {
    SetTilingExtentLocked(width, height);
    SetTilesLocked(tiles.data(), u32(tiles.size()));
  });
  if (g_trace.on) [[unlikely]] {
    if (Device d = DeviceAt(dev)) TraceEvent(d, fmt::format("BEGIN TILING flags {:X}, {} tiles, {}x{}", ctx.r4.u32, tiles.size(), width, height));
  }
  t_tiling_width = width;
  t_tiling_height = height;
  __imp__sub_826F19A8(ctx, base);
  t_tiling_width = t_tiling_height = 0;
}

// HRESULT EndTiling(dev r3, ResolveFlags r4, -, D3DBaseTexture *pDestTexture r6, const D3DVECTOR4 *pClearColor r7)
// [826F1F08]: a Resolve a tile (each through Resolve's hook), then the end of the tiling.
extern "C" REX_FUNC(sub_826F1F08) {
  const u32 dev = ctx.r3.u32;
  __imp__sub_826F1F08(ctx, base);
  if (!Active()) return;
  if (g_trace.on) [[unlikely]] {
    if (Device d = DeviceAt(dev)) TraceEvent(d, "END TILING");
  }
  render_thread::Queue([] {
    SetTilingExtentLocked(0, 0);
    SetTilesLocked(nullptr, 0);
  });
}

// 827063D0(dev r3, ...): the deferred tiling blocks to the worker (see the top of this file). The blocks in flight,
// dev+0x2A78, are left as they were.
extern "C" REX_FUNC(sub_827063D0) {
  if (!Active()) {
    __imp__sub_827063D0(ctx, base);
    return;
  }
  constexpr u32 kBlocksInFlight = 0x2A78;
  Device d = DeviceAt(ctx.r3.u32);
  const u32 in_flight = d ? d.W(kBlocksInFlight) : 0;
  __imp__sub_827063D0(ctx, base);
  if (d) d.SetW(kBlocksInFlight, in_flight);
}
