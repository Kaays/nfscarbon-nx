// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: the parameters of the game's effects, taken to the device natively.
//
// sub_827780F8 is the effect library's commit: before a draw it takes every parameter that changed since the last
// one to the Direct3D device. Its four float constant loops (vertex and pixel shader, once for the effect's own
// parameters and once for the shared ones) are most of its time, and it was 10 % of the game's render execution
// thread in a race (console stack sampling, collector_usa, 2026-12-23): the game's own compiler kept every
// counter and pointer of them on the stack, so a 16-byte copy costs about twenty loads and stores.
//
// Here those loops run natively, in the same order. That alone did not make the function cheaper: a second sampling
// still had 10.5 % there, 65 % of it in the twelve loops of the other kinds (integer and boolean constants, textures;
// own and shared), nearly always going over their words of changed bits only to find none. So the textures are set here
// too, with the game's own function, and the other kinds are looked at once, all their masks together:
//   nothing left       the changed bits are cleared here as the game does and its function is not run at all
//   only render states its function runs with both word counts 0, so that it goes over no loop
//   something else     its function does that, given a copy of the pass table in which the masks of what was done here
//                      are zero. The game's own table is not touched.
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
#include <initializer_list>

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
constexpr uint32_t kStates = 692;         // bits 0x30: the pass's render states and sampler states are to be set
constexpr uint32_t kOtherShared = 696;    // not 0: the shared loops may use a global pass table instead
constexpr uint32_t kDevice = 700;

// The pass table: the masks' addresses, then the entries'.
constexpr uint32_t kOwnVertexMask = 0, kOwnPixelMask = 4, kSharedVertexMask = 32, kSharedPixelMask = 36;
constexpr uint32_t kOwnOther[4] = {8, 12, 16, 20}, kSharedOther[4] = {40, 44, 48, 52};  // integers, booleans
constexpr uint32_t kOwnTextures[2] = {24, 28}, kSharedTextures[2] = {56, 60};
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

// One texture loop: set(slot, texture, the slot's bit in the device's changed bits) for each. 'field' as above, the
// slot in its bits 22-29.
template <class SetTexture>
[[gnu::always_inline]] inline void TextureLoop(uint8_t* base, uint32_t words, uint32_t changed, uint32_t mask,
                                               uint32_t entries, uint32_t params, uint32_t values, uint32_t field,
                                               SetTexture&& set) {
  for (uint32_t i = 0; i < words; ++i) {
    uint64_t todo = Load64(base, changed + i * 8) & Load64(base, mask + i * 8);
    const uint32_t row = entries + i * 1024;
    while (todo) {
      const uint32_t bit = uint32_t(__builtin_clzll(todo));
      todo &= ~(uint64_t(1) << (63 - bit));
      const uint32_t entry = row + bit * 16;
      const uint32_t slot = (Load32(base, entry + field) >> 22) & 0xFF;
      const uint32_t param = params + ((Load32(base, entry) >> 15) & 0x1FFF8);
      const uint32_t texture = Load32(base, values + ((Load32(base, param + 4) << 4) & 0xFFFF0));
      const uint32_t at = slot + 32;
      set(slot, texture, at & 64 ? uint64_t(0) : uint64_t(1) << 63 >> (at & 63));
    }
  }
}

// Whether one of the four masks has a changed parameter.
[[gnu::always_inline]] inline bool Any(const uint8_t* base, uint32_t words, uint32_t changed, uint32_t table,
                                       const uint32_t (&masks)[4]) {
  const uint32_t m0 = Load32(base, table + masks[0]), m1 = Load32(base, table + masks[1]);
  const uint32_t m2 = Load32(base, table + masks[2]), m3 = Load32(base, table + masks[3]);
  uint64_t any = 0;
  for (uint32_t i = 0; i < words; ++i) {
    any |= Load64(base, changed + i * 8) & (Load64(base, m0 + i * 8) | Load64(base, m1 + i * 8) |
                                            Load64(base, m2 + i * 8) | Load64(base, m3 + i * 8));
  }
  return any != 0;
}

enum class Result {
  kRefused,  // nothing was done: not an effect this expects
  kRest,     // the game's function has something left: with *own_words and *shared_words as the counts of words
  kAll,      // everything was done
};

// Everything that can be done here, and the pass table for the rest at 'scratch' (guest memory: kScratchBytes).
constexpr uint32_t kScratchBytes = kPassTableBytes + kMostWords * 8;
template <class SetTexture>
inline Result Commit(uint8_t* base, uint32_t effect, uint32_t scratch, uint32_t* rest_own, uint32_t* rest_shared,
                     SetTexture&& set) {
  const uint32_t own_words = Load32(base, effect + kOwnWords);
  const uint32_t shared_words = Load32(base, effect + kSharedWords);
  if (own_words > kMostWords || shared_words > kMostWords) return Result::kRefused;
  const uint32_t table = Load32(base, effect + kPassTable);
  const uint32_t device = Load32(base, effect + kDevice);
  const bool shared = Load32(base, effect + kOtherShared) == 0;

  const uint32_t own_params = Load32(base, effect + kOwnParams);
  const uint32_t own_values = Load32(base, effect + kOwnValues);
  const uint32_t own_entries = Load32(base, table + kOwnEntries);
  CopyLoop(base, own_words, effect, Load32(base, table + kOwnVertexMask), own_entries, own_params, own_values, device,
           4, 112, 0);
  CopyLoop(base, own_words, effect, Load32(base, table + kOwnPixelMask), own_entries, own_params, own_values, device,
           8, 368, 8);
  for (uint32_t k = 0; k < 2; ++k) {
    TextureLoop(base, own_words, effect, Load32(base, table + kOwnTextures[k]), own_entries, own_params, own_values,
                4 + k * 4, set);
  }
  const bool own_left = Any(base, own_words, effect, table, kOwnOther);

  const uint32_t changed = Load32(base, effect + kSharedChanged);
  bool shared_left = !shared;
  if (shared) {
    const uint32_t params = Load32(base, Load32(base, effect + kSharedParams));
    const uint32_t values = Load32(base, Load32(base, effect + kSharedValues));
    const uint32_t entries = Load32(base, table + kSharedEntries);
    CopyLoop(base, shared_words, changed, Load32(base, table + kSharedVertexMask), entries, params, values, device, 4,
             112, 0);
    CopyLoop(base, shared_words, changed, Load32(base, table + kSharedPixelMask), entries, params, values, device, 8,
             368, 8);
    for (uint32_t k = 0; k < 2; ++k) {
      TextureLoop(base, shared_words, changed, Load32(base, table + kSharedTextures[k]), entries, params, values,
                  4 + k * 4, set);
    }
    shared_left = Any(base, shared_words, changed, table, kSharedOther);
  }

  if (!own_left && !shared_left && (Load32(base, effect + kStates) & 0x30) == 0) {
    // The game ends with two dcbzl: the 128 bytes of changed bits, its own and the shared ones.
    std::memset(base + (effect & ~127u), 0, 128);
    std::memset(base + (changed & ~127u), 0, 128);
    return Result::kAll;
  }
  *rest_own = own_left ? own_words : 0;
  *rest_shared = shared_left ? shared_words : 0;
  uint8_t copy[kPassTableBytes];
  std::memcpy(copy, base + table, kPassTableBytes);
  std::memcpy(base + scratch, copy, kPassTableBytes);
  const uint32_t zeros = scratch + kPassTableBytes;
  std::memset(base + zeros, 0, kMostWords * 8);
  for (uint32_t mask : {kOwnVertexMask, kOwnPixelMask, kOwnTextures[0], kOwnTextures[1]})
    Store32(base, scratch + mask, zeros);
  if (shared) {
    for (uint32_t mask : {kSharedVertexMask, kSharedPixelMask, kSharedTextures[0], kSharedTextures[1]})
      Store32(base, scratch + mask, zeros);
  }
  return Result::kRest;
}

}  // namespace nfscarbon::effect_native

#ifndef NFSCARBON_EFFECT_NATIVE_TEST
#include <atomic>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/platform.h>

#include "../generated/default/nfscarbon_pch.h"

REXCVAR_DEFINE_BOOL(nfscarbon_effect_native, true, "Carbon",
                    "The parameters of the game's effects (float constants, textures) taken to the device natively (the "
                    "same results). false = the recompiled code");

namespace nfscarbon::effect_native {

// How many calls came here and how they ended, once in the log. Only the thread that executes the frame counts.
[[gnu::noinline]] void Report(const uint32_t (&ends)[3]) {
  REXLOG_INFO("[effect] a million commits (nfscarbon_effect_native): {} done natively, {} with a rest for the game's "
              "function, {} refused", ends[2], ends[1], ends[0]);
}
[[gnu::always_inline]] inline void Count(Result result) {
  static uint32_t g_calls = 0, g_ends[3] = {};
  ++g_ends[uint32_t(result)];
  if (++g_calls == 1000000) [[unlikely]] Report(g_ends);
}

}  // namespace nfscarbon::effect_native

extern "C" void __imp__sub_827780F8(PPCContext& __restrict ctx, uint8_t* base);
// The device's SetTexture (r3 = device, r4 = slot, r5 = texture, r6 = the slot's changed bit). Not hooked.
extern "C" void __imp__sub_826E3098(PPCContext& __restrict ctx, uint8_t* base);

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
  en::Store32(base, frame, sp);
  ctx.r1.u64 = frame;
  const uint32_t device = en::Load32(base, effect + en::kDevice);
  uint32_t rest_own = 0, rest_shared = 0;
  const en::Result result = en::Commit(base, effect, frame + 96, &rest_own, &rest_shared,
                                       [&](uint32_t slot, uint32_t texture, uint64_t bit) {
                                         ctx.r3.u64 = device;
                                         ctx.r4.u64 = slot;
                                         ctx.r5.u64 = texture;
                                         ctx.r6.u64 = bit;
                                         __imp__sub_826E3098(ctx, base);
                                       });
  en::Count(result);
  if (result == en::Result::kRest) {
    const uint32_t table = en::Load32(base, effect + en::kPassTable);
    const uint32_t own_words = en::Load32(base, effect + en::kOwnWords);
    const uint32_t shared_words = en::Load32(base, effect + en::kSharedWords);
    en::Store32(base, effect + en::kPassTable, frame + 96);
    en::Store32(base, effect + en::kOwnWords, rest_own);
    en::Store32(base, effect + en::kSharedWords, rest_shared);
    ctx.r3.u64 = effect;
    __imp__sub_827780F8(ctx, base);
    en::Store32(base, effect + en::kPassTable, table);
    en::Store32(base, effect + en::kOwnWords, own_words);
    en::Store32(base, effect + en::kSharedWords, shared_words);
  }
  ctx.r1.u64 = sp;
  if (result == en::Result::kRefused) {
    ctx.r3.u64 = effect;
    __imp__sub_827780F8(ctx, base);
  }
}
#endif
