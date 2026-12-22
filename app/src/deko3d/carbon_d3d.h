// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: Carbon's layer for the deko3d renderer at Direct3D level (docs/deko3d-port.md, "Carbon's layer").
//
// The model is nfsmw-nx's src/nfsmw_motor (StevensND, GPL-3.0), on which this layer is based: Carbon's own D3D keeps
// running and its setters keep the device; only what talks to the GPU is replaced. Built only with NFSCARBON_DEKO3D,
// active only when the renderer is chosen (nfscarbon_renderer = "deko3d"); otherwise every hook runs the original.
//
// Addresses are the USA image's; tools/region_sources.py translates them for each edition.
#pragma once

#include <bit>
#include <cstdint>

#include <rex/types.h>

#include "renut_engine/gpu/d3d/d3d.h"
#include "renut_engine/gpu/d3d/d3d_native.h"  // TouchBit, TouchSlotOf and g_touch (the chunks' marks)
#include "renut_engine/gpu/guest/guest_memory.h"

namespace nfscarbon::d3d {

using renut::gpu::GuestPtr;

// nfscarbon_renderer == "deko3d", read once (the choice holds for the whole session).
bool Active();
// The renderer is up and not shutting down.
bool Ready();

// Carbon's device fields the layer reads beyond d3d_carbon.h's (app/src/deko3d/d3d_carbon.h has the evidence).
constexpr u32 kFenceCompletionBlock = 0x2A10;  // -> fb: +0 the last completed fence, +4 the ring position | generation
constexpr u32 kNextFence = 0x2A1C;             // Fence 826DB748 writes it, then raises it by 2
constexpr u32 kKickRing = 0x3298;              // Fence stores m_pRing here
constexpr u32 kKickGeneration = 0x329C;        // and the ring's generation word (+0x38D0) here; fb+4 = ring | gen & 3

// A guest device, read and written in place. A write that changes a field marks its chunks for the queue's deltas,
// as the game's own setters do in nfsmw-nx's layer.
struct Device {
  u32 va = 0;
  u8 *bytes = nullptr;

  explicit operator bool() const { return bytes != nullptr; }

  void Mark(u32 offset, u32 size) const {
    renut::gpu::native::g_touch[renut::gpu::native::TouchSlotOf(va)].chunks |=
        renut::gpu::native::TouchBit(offset) | renut::gpu::native::TouchBit(offset + size - 1);
  }
  u32 W(u32 offset) const { return *reinterpret_cast<const be_u32 *>(bytes + offset); }
  void SetW(u32 offset, u32 value) {
    be_u32 &w = *reinterpret_cast<be_u32 *>(bytes + offset);
    if (u32(w) == value) return;
    w = value;
    Mark(offset, 4);
  }
  u8 B(u32 offset) const { return bytes[offset]; }
  float F(u32 offset) const { return std::bit_cast<float>(W(offset)); }
  u64 Q(u32 offset) const { return *reinterpret_cast<const be_u64 *>(bytes + offset); }
  void SetQ(u32 offset, u64 value) {
    be_u64 &q = *reinterpret_cast<be_u64 *>(bytes + offset);
    if (u64(q) == value) return;
    q = value;
    Mark(offset, 8);
  }
};

inline Device DeviceAt(u32 va) {
  return Device{va, va ? GuestPtr<u8>(va) : nullptr};
}

// A guest word written by the host (fence completion blocks and the like).
inline void WriteGuest32(u32 va, u32 value) {
  if (auto *p = GuestPtr<be_u32>(va)) *p = value;
}

// CBlocker_Check's step with this renderer (src/ring_wait_hook.cpp hands over to it): runs the callbacks that are due
// and waits up to 2 ms for the render thread to complete something. Returns whether the caller keeps waiting.
// `caller` is the return address of the wait loop (its log line; 2026-12-21 first boot: the game stopped after one frame).
bool WaitStep(uint32_t caller, uint32_t blocker);

// Counters of the layer's hooks, logged every 2 s from the hooks themselves ([deko3d_d3d] hooks), while the game runs
// this renderer. A summary that stops says the game stopped calling Direct3D's waits, fences and presents.
enum class Counter { kFence, kInsertCallback, kWait, kSync, kSwap, kDraw, kClear, kResolve, kCount };
void Count(Counter c);
void MaybeReport(u32 dev);
// At each Swap: ends a traced frame and starts the next one due ([deko3d_frame], carbon_d3d_draw.cpp).
void TraceSwap();
// A pixel shader the game has made, by its object's address, with its container's hash (carbon_d3d_resources.cpp): the
// speed blur's blend is known by it, and a traced frame names its passes' shaders.
void NotePixelShader(u32 object, u64 hash);
// At each Swap: the game's Options > Video rows this renderer has an equal for, when they change.
void ApplyVideoOptions();

}  // namespace nfscarbon::d3d
