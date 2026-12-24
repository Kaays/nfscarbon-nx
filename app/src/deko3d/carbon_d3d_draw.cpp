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
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
#include <algorithm>
#include <atomic>
#include <bit>
#include <cstring>
#include <mutex>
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
REXCVAR_DEFINE_BOOL(nfscarbon_deko3d_index_address, true, "NFSCarbon/deko3d",
                    "deko3d renderer: with nfscarbon_deko3d_copy_indices, a draw takes only the address of its index list "
                    "when the game calls it; the render thread reads the list there. false: the list is copied")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(nfscarbon_deko3d_skip_ring_copies, true, "NFSCarbon/deko3d",
                    "deko3d renderer: the game's draws do not copy their shader constants into the GPU command ring, which "
                    "nobody reads with this renderer. false: they do, as on the Xbox 360")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

// The first renderer's key, so an older nfscarbon.toml that has it off goes on working.
REXCVAR_DEFINE_BOOL(carbon_gpu_motion_blur, true, "Carbon",
                    "The game's speed blur (it grows with speed and the NOS). false = always sharp. The game menu's row");

namespace nfscarbon::d3d {
namespace {

// The pixel shaders the game has made (NotePixelShader), for the traced frames' names.
std::mutex g_pixel_shaders_mutex;
std::unordered_map<u32, u64> g_pixel_shaders;

constexpr u32 kPixelShader = 0x307C;  // d3d_carbon.h

// The speed blur: a full-screen blend at the end of the bloom chain, colour = sharp + (blurred - sharp) * c173.x * alpha,
// c173.x the amount the game sets each frame. With carbon_gpu_motion_blur off that draw is queued with 0 there, so the
// sharp picture goes through; the chain itself still runs, as the pause screen and the cutscenes in races read it. (The
// try of 2026-12-22 wrote c0.x: the first renderer packed the constants, and c0 was only the first one of the pack.)
constexpr u64 kSpeedBlurBlend = 0x3B8A8C3126B9085Cull;
constexpr u32 kSpeedBlurAmount = 0x1700 + 173 * 16;                // the device's pixel constants (d3d_carbon.h)
constexpr u64 kSpeedBlurGroup = u64(1) << (63 - 173 / 4);          // c172-c175 in the masks of the flushed groups
std::atomic<u32> g_speed_blur[4] = {};                             // the game's objects with that shader

// Around a draw's QueueDraw / QueueDeferredDraw, which both take the device's constants before they return. Only in the
// draws without indices: the game draws its full-screen quads with them (one draw of four vertices in the traced frames),
// and the indexed ones, nearly all of a frame, are left as they are.
class SpeedBlurOff {
 public:
  explicit SpeedBlurOff(const Device &d) {
    const u32 ps = d.W(kPixelShader);
    bool blur = false;
    for (const auto &object : g_speed_blur) blur |= ps != 0 && object.load(std::memory_order_relaxed) == ps;
    if (blur && !REXCVAR_GET(carbon_gpu_motion_blur)) [[unlikely]] Take(d);
  }
  ~SpeedBlurOff() {
    if (word_) [[unlikely]] Set(amount_);
  }
  SpeedBlurOff(const SpeedBlurOff &) = delete;
  SpeedBlurOff &operator=(const SpeedBlurOff &) = delete;

 private:
  [[gnu::noinline, gnu::cold]] void Take(const Device &d) {
    word_ = reinterpret_cast<be_u32 *>(d.bytes + kSpeedBlurAmount);
    amount_ = *word_;
    Set(0);
    static u32 noted = 0;  // the first draw, and the first one the game wanted blurred
    const bool some = std::bit_cast<float>(amount_) != 0.0f;
    if (!(noted & 1) || (some && !(noted & 2))) {
      noted |= some ? 3 : 1;
      REXLOG_INFO("[motion blur] off: its blend is drawn with amount 0 (the game's here: {:.3f})",
                  std::bit_cast<float>(amount_));
    }
  }
  [[gnu::noinline]] void Set(u32 value) {
    *word_ = value;
    NoteFlushedConstantGroups(0, kSpeedBlurGroup);  // compared by the next capture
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

// Before one of Carbon's draws: the constants and the register groups of masks 0, 1, 3 and 4 marked as sent already, so
// its FlushState does not copy them into the ring nobody reads (up to 8 KB of constants a draw). Mask 2's stay: its path
// (826FCC20) also writes the device. Checked by running the three draws of the console build in an emulator, 180 random
// states each way: the device ends the same, byte for byte, but for the ring's own pointers. A shorter ring also means
// fewer of its segments' fences, each of which makes the host check its copies again.
void SkipRingCopies(const Device &d) {
  static const bool on = REXCVAR_GET(nfscarbon_deko3d_skip_ring_copies);
  if (!on) return;
  std::memset(d.bytes + 0x00, 0, 16);
  std::memset(d.bytes + 0x18, 0, 16);
}

// What the inlined FlushState cleaned (it clears only what was set, so the masks before are what it flushed).
void NoteFlushed(const PendingMasks &before) {
  NoteFlushedConstantGroups(before.vs, before.ps);
  NoteFlushedTags(before.w2, before.w3, before.w4);
}

// Clear, Resolve and the tilings send registers of their own and clear their dirty bits (826F35D0, 826F4698: the packets',
// never the constants'): every register counts as sent, so the next draw's snapshot compares everything it can read.
void NoteAllFlushed() {
  if (Active()) NoteFlushedTags(~u64(0), ~u64(0), ~u64(0));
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

// A 16-bit list: left where it is for the render thread (guest_list), or, to be copied now, its range found: read here,
// just before the copy, it is in this thread's cache for it. Noinline: the hook around it keeps the flow of its profile.
[[gnu::noinline]] void ListAtTheCall(DrawCall &call) noexcept {
  static const bool by_address = REXCVAR_GET(nfscarbon_deko3d_index_address);
  if (!by_address || !renut::gpu::GuestListsHold()) {
    renut::gpu::IndexRange16(call.up_indices, call.count, call.up_lo, call.up_hi);
    call.up_ranged = true;
    return;
  }
  call.guest_list = true;
  static u32 tick = 0;
  if ((++tick & 127) == 0) [[unlikely]] {
    const u32 check = renut::gpu::IndexListCheck(call.up_indices, size_t(call.count) * 2);
    call.up_hi = uint16_t(check >> 16);
    call.up_lo = uint16_t(check);
    call.guest_checked = true;
  }
}

// Points an indexed draw at its indices in guest memory for QueueDraw to copy now; returns their bytes (0: left to the
// render thread, as before). Without it races drew torn cars and roads (2026-12-21/22): meshes with other lists' indices
// (corners past the mesh's vertices fall on its origin), right again standing still. The Xbox 360's GPU takes a draw's
// index address from its packet, written at the call; the engine reads the index buffer's header on the render thread, up
// to a frame later, while Carbon's race prepares its next frame on another thread. The lists' own bytes do not change
// in between (0 of 3.2 million), but the headers do: 45 of 20,552 looked at in one stretch of a race pointed at another
// list by the time of their draw (the console, 2026-12-22).
// So the address is what has to be taken at the call, not the list: a 16-bit list stays in guest memory, where the render
// thread reads it once, into its upload ring (nfscarbon_deko3d_index_address). Looking through every list for its range
// and copying it was 6 % of the execution thread. One list in 128 is checked again at its draw; one that changed (the
// guest's own GPU would have read it late as well, so none should) has them copied from then on.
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
  if (!wide && call.count) {
    ListAtTheCall(call);
  }
  return (call.count * size) & (u32(call.guest_list) - 1);  // 0: nothing to copy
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
  std::lock_guard lock(g_pixel_shaders_mutex);
  g_pixel_shaders[object] = hash;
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
  SkipRingCopies(d);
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
  SkipRingCopies(d);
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
  if (d) SkipRingCopies(d);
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
  if (!d) {
    QueueDeferredDraw(dev, call, p, u32(bytes));
    return;
  }
  TraceDraw(d, count);
  const SpeedBlurOff blur(d);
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
  NoteAllFlushed();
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
  NoteAllFlushed();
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
  NoteAllFlushed();
  t_tiling_width = t_tiling_height = 0;
}

// HRESULT EndTiling(dev r3, ResolveFlags r4, -, D3DBaseTexture *pDestTexture r6, const D3DVECTOR4 *pClearColor r7)
// [826F1F08]: a Resolve a tile (each through Resolve's hook), then the end of the tiling.
extern "C" REX_FUNC(sub_826F1F08) {
  const u32 dev = ctx.r3.u32;
  __imp__sub_826F1F08(ctx, base);
  NoteAllFlushed();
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
  NoteAllFlushed();
  if (d) d.SetW(kBlocksInFlight, in_flight);
}
