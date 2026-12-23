// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: the float constants of the game's effects, copied natively.
//
// sub_827780F8 is the effect library's commit: before a draw it takes every parameter that changed since the last
// one to the Direct3D device. Its four float constant loops (vertex and pixel shader, once for the effect's own
// parameters and once for the shared ones) are most of its time, and it was 10 % of the game's render execution
// thread in a race (console stack sampling, collector_usa, 2026-12-23): the game's own compiler kept every
// counter and pointer of them on the stack, so a 16-byte copy costs about twenty loads and stores.
//
// Here those loops run natively, in the same order, and then the game's function does the rest (render states,
// integer and boolean constants, textures, the shared parameters' other kinds, clearing the changed bits). It is
// given a copy of the pass table in which the masks of the loops done here are zero, so it skips them. The game's
// own table is not touched.
//
// For each word i of the changed bits, from the top bit down, one entry of 16 bytes a bit:
//   +0  bits 18-31: parameter number (8 bytes each in the parameter table; +4 there: where its value is)
//   +4  (vertex) / +8 (pixel)  bits 0-9: first register, bits 10-11: registers minus one
// The value goes to the device's constants (+0x700 vertex, +0x1700 pixel) and the bits of the groups of four
// registers it covers are set in the device's changed bits (+0 / +8).
//
// Checked against the recompiled function (the console build in an emulator, random tables): the same memory after it.

#include <cstdint>
#include <cstring>

namespace nfscarbon::effect_native {

inline uint32_t Load32(const uint8_t* base, uint32_t a) {
  uint32_t v;
  std::memcpy(&v, base + a, 4);
  return __builtin_bswap32(v);
}
inline uint64_t Load64(const uint8_t* base, uint32_t a) {
  uint64_t v;
  std::memcpy(&v, base + a, 8);
  return __builtin_bswap64(v);
}
inline void Store32(uint8_t* base, uint32_t a, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + a, &v, 4);
}
inline void Store64(uint8_t* base, uint32_t a, uint64_t v) {
  v = __builtin_bswap64(v);
  std::memcpy(base + a, &v, 8);
}

// The effect (r3), as far as it is used here.
constexpr uint32_t kSharedChanged = 256;  // -> changed bits of the shared parameters
constexpr uint32_t kOwnParams = 264;      // -> parameter table of the effect's own parameters
constexpr uint32_t kSharedParams = 268;   // -> -> the shared ones
constexpr uint32_t kOwnWords = 288;       // words of changed bits
constexpr uint32_t kSharedWords = 292;
constexpr uint32_t kOwnValues = 296;      // -> values
constexpr uint32_t kSharedValues = 300;   // -> -> the shared ones
constexpr uint32_t kPassTable = 536;
constexpr uint32_t kOtherShared = 696;    // not 0: the shared loops may use a global pass table instead
constexpr uint32_t kDevice = 700;

// The pass table: the masks' addresses, then the entries'.
constexpr uint32_t kOwnVertexMask = 0, kOwnPixelMask = 4, kSharedVertexMask = 32, kSharedPixelMask = 36;
constexpr uint32_t kOwnEntries = 64, kSharedEntries = 68;
constexpr uint32_t kPassTableBytes = 96;  // the function reads up to +80

constexpr uint32_t kMostWords = 16;

// One loop. 'field': where in the entry the registers are; 'first': the constants' first register in the device in
// units of 16 bytes; 'bits': the device's changed bits.
[[gnu::always_inline]] inline void CopyLoop(uint8_t* base, uint32_t words, uint32_t changed, uint32_t mask,
                                            uint32_t entries, uint32_t params, uint32_t values, uint32_t device,
                                            uint32_t field, uint32_t first, uint32_t bits) {
  uint64_t touched = 0;
  for (uint32_t i = 0; i < words; ++i) {
    uint64_t todo = Load64(base, changed + i * 8) & Load64(base, mask + i * 8);
    const uint32_t row = entries + i * 1024;
    while (todo) {
      const uint32_t bit = uint32_t(__builtin_clzll(todo));
      todo &= ~(uint64_t(1) << (63 - bit));
      const uint32_t entry = row + bit * 16;
      const uint32_t where = Load32(base, entry + field);
      const uint32_t param = params + ((Load32(base, entry) >> 15) & 0x1FFF8);
      const uint32_t from = values + ((Load32(base, param + 4) << 4) & 0xFFFF0);
      const uint32_t reg = where & 0x3FF;
      const uint32_t more = (where >> 10) & 3;
      const uint32_t to = device + (reg + first) * 16;
      for (uint32_t k = 0; k <= more; ++k) {
        uint64_t v[2];
        std::memcpy(v, base + ((from + k * 16) & ~15u), 16);
        std::memcpy(base + ((to + k * 16) & ~15u), v, 16);
      }
      const uint32_t group = reg >> 2;
      const uint32_t span = ((more + reg) >> 2) - group;
      if (group < 64) touched |= uint64_t(int64_t(uint64_t(1) << 63) >> span) >> group;
    }
  }
  if (touched) Store64(base, device + bits, Load64(base, device + bits) | touched);
}

// The loops that can be done here, and the pass table for the rest at 'scratch' (guest memory: kScratchBytes).
// Returns false, with nothing done, when the effect is not one this expects.
constexpr uint32_t kScratchBytes = kPassTableBytes + kMostWords * 8;
inline bool CopyFloats(uint8_t* base, uint32_t effect, uint32_t scratch, bool* shared_too) {
  const uint32_t own_words = Load32(base, effect + kOwnWords);
  const uint32_t shared_words = Load32(base, effect + kSharedWords);
  if (own_words > kMostWords || shared_words > kMostWords) return false;
  const uint32_t table = Load32(base, effect + kPassTable);
  const uint32_t device = Load32(base, effect + kDevice);
  const bool shared = Load32(base, effect + kOtherShared) == 0;
  *shared_too = shared;

  uint8_t copy[kPassTableBytes];
  std::memcpy(copy, base + table, kPassTableBytes);
  std::memcpy(base + scratch, copy, kPassTableBytes);
  const uint32_t zeros = scratch + kPassTableBytes;
  std::memset(base + zeros, 0, kMostWords * 8);
  Store32(base, scratch + kOwnVertexMask, zeros);
  Store32(base, scratch + kOwnPixelMask, zeros);

  const uint32_t own_params = Load32(base, effect + kOwnParams);
  const uint32_t own_values = Load32(base, effect + kOwnValues);
  const uint32_t own_entries = Load32(base, table + kOwnEntries);
  CopyLoop(base, own_words, effect, Load32(base, table + kOwnVertexMask), own_entries, own_params, own_values, device,
           4, 112, 0);
  CopyLoop(base, own_words, effect, Load32(base, table + kOwnPixelMask), own_entries, own_params, own_values, device,
           8, 368, 8);
  if (shared) {
    Store32(base, scratch + kSharedVertexMask, zeros);
    Store32(base, scratch + kSharedPixelMask, zeros);
    const uint32_t changed = Load32(base, effect + kSharedChanged);
    const uint32_t params = Load32(base, Load32(base, effect + kSharedParams));
    const uint32_t values = Load32(base, Load32(base, effect + kSharedValues));
    const uint32_t entries = Load32(base, table + kSharedEntries);
    CopyLoop(base, shared_words, changed, Load32(base, table + kSharedVertexMask), entries, params, values, device, 4,
             112, 0);
    CopyLoop(base, shared_words, changed, Load32(base, table + kSharedPixelMask), entries, params, values, device, 8,
             368, 8);
  }
  return true;
}

}  // namespace nfscarbon::effect_native

#ifndef NFSCARBON_EFFECT_NATIVE_TEST
#include <atomic>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/platform.h>

#include "../generated/default/nfscarbon_pch.h"

REXCVAR_DEFINE_BOOL(nfscarbon_effect_native, true, "Carbon",
                    "Native copies of the float constants of the game's effects (the same results). false = the "
                    "recompiled code");

namespace nfscarbon::effect_native {

// How many calls came here and how many had all four loops done here, once in the log.
[[gnu::noinline]] void Count(bool done, bool shared_too) {
  static std::atomic<uint32_t> g_calls{0}, g_whole{0}, g_refused{0};
  if (!done) g_refused.fetch_add(1, std::memory_order_relaxed);
  else if (shared_too) g_whole.fetch_add(1, std::memory_order_relaxed);
  if (g_calls.fetch_add(1, std::memory_order_relaxed) + 1 == 1000000) {
    REXLOG_INFO("[effect] a million commits (nfscarbon_effect_native): {} with all four loops native, {} refused",
                g_whole.load(std::memory_order_relaxed), g_refused.load(std::memory_order_relaxed));
  }
}

}  // namespace nfscarbon::effect_native

extern "C" void __imp__sub_827780F8(PPCContext& __restrict ctx, uint8_t* base);
extern "C" REX_FUNC(sub_827780F8) {
  namespace en = nfscarbon::effect_native;
  if (!REXCVAR_GET(nfscarbon_effect_native)) {
    __imp__sub_827780F8(ctx, base);
    return;
  }
  // A stack frame of its own: the callee writes to its caller's parameter area (+16 to +79), the scratch is above it.
  const uint32_t effect = ctx.r3.u32;
  const uint32_t sp = ctx.r1.u32;
  constexpr uint32_t kFrame = 96 + en::kScratchBytes;
  static_assert(kFrame % 16 == 0);
  const uint32_t frame = sp - kFrame;
  bool shared_too = false;
  const bool done = en::CopyFloats(base, effect, frame + 96, &shared_too);
  en::Count(done, shared_too);
  if (!done) {
    __imp__sub_827780F8(ctx, base);
    return;
  }
  const uint32_t table = en::Load32(base, effect + en::kPassTable);
  en::Store32(base, frame, sp);
  en::Store32(base, effect + en::kPassTable, frame + 96);
  ctx.r1.u64 = frame;
  __imp__sub_827780F8(ctx, base);
  ctx.r1.u64 = sp;
  en::Store32(base, effect + en::kPassTable, table);
}
#endif
