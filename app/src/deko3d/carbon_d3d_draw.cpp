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
#include <cstring>
#include <vector>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "carbon_d3d.h"
#include "renut_engine/gpu/backend/queued.h"
#include "renut_engine/gpu/backend/render_thread.h"
#include "renut_engine/gpu/render/draw.h"
#include "renut_engine/gpu/render/surfaces.h"

using namespace renut::gpu;

namespace nfscarbon::d3d {
namespace {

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

}  // namespace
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
  QueueDraw(dev, call, 0, 0);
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
  __imp__sub_826F19A8(ctx, base);
}

// HRESULT EndTiling(dev r3, ResolveFlags r4, -, D3DBaseTexture *pDestTexture r6, const D3DVECTOR4 *pClearColor r7)
// [826F1F08]: a Resolve a tile (each through Resolve's hook), then the end of the tiling.
extern "C" REX_FUNC(sub_826F1F08) {
  __imp__sub_826F1F08(ctx, base);
  if (!Active()) return;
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
