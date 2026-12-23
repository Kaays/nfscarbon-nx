// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: the game's visibility test of a box, native.
//
// The game tests the box of every node and object of the scenery, and of the cars, against the six planes of a view,
// one plane after the other. It was the hottest function of the thread that prepares the frame (3.0 % of it in crowded
// races, console stack sampling, collector_usa, 2026-12-23): in the recompiled code every single precision operation
// goes through double precision and back, and each plane's two sums wait for the ones before.
//
// Here the planes are done four at a time. The answer is the game's: 0 outside one plane, 1 across one, 2 inside all.
//
// Not a hook: tools/prefetch_hints.py puts the call at the start of the recompiled function (found by its
// instructions, so in every edition whose direct calls take their arguments in registers), and its callers keep their
// direct call. The function takes
//   view    -> +0: a pointer to the view's data, the planes at +320 (a, b, c, d each)
//   lo, hi  -> the box's corners (3 floats each)
//   matrix  -> 0, or the box's place (4 rows of 4 floats): the box is then the one around the moved box
// 'half' and 'zero' are the addresses of the game's two constants.

#include <cstdint>
#include <cstring>

// C names: the recompiled functions that name these are extern "C", and so is what is declared inside them.
extern "C" {
uint64_t nfscarbon_frustum_test(const uint8_t* base, uint32_t view, uint32_t lo_at, uint32_t hi_at, uint32_t matrix,
                                uint32_t half_at, uint32_t zero_at);
// The switch: read by the recompiled function at every call, set when the settings are loaded.
extern bool nfscarbon_frustum_native;
}
bool nfscarbon_frustum_native = false;

#if defined(__aarch64__)
#include <arm_neon.h>

namespace {

[[gnu::always_inline]] inline uint32_t Word(const uint8_t* base, uint32_t a) {
  uint32_t v;
  std::memcpy(&v, base + a, 4);
  return __builtin_bswap32(v);
}

// The three floats at 'a' in the game's byte order (the fourth lane: 0).
[[gnu::always_inline]] inline float32x4_t Point(const uint8_t* base, uint32_t a) {
  uint64_t xy;
  uint32_t z;
  std::memcpy(&xy, base + a, 8);
  std::memcpy(&z, base + a + 8, 4);
  const uint64x2_t v = vsetq_lane_u64(z, vdupq_n_u64(xy), 1);
  return vreinterpretq_f32_u8(vrev32q_u8(vreinterpretq_u8_u64(v)));
}

[[gnu::always_inline]] inline float32x4_t Row(const uint8_t* base, uint32_t a) {
  return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(base + (a & ~15u))));
}

[[gnu::always_inline]] inline float32x4_t Swapped(uint32x4_t v) {
  return vreinterpretq_f32_u8(vrev32q_u8(vreinterpretq_u8_u32(v)));
}

}  // namespace

uint64_t nfscarbon_frustum_test(const uint8_t* base, uint32_t view, uint32_t lo_at, uint32_t hi_at, uint32_t matrix,
                                uint32_t half_at, uint32_t zero_at) {
  float32x4_t lo = Point(base, lo_at);
  float32x4_t hi = Point(base, hi_at);
  if (matrix) {
    const float32x4_t r0 = Row(base, matrix), r1 = Row(base, matrix + 16), r2 = Row(base, matrix + 32);
    const float32x4_t r3 = Row(base, matrix + 48);
    const float32x4_t x0 = vmulq_laneq_f32(r0, lo, 0), x1 = vmulq_laneq_f32(r0, hi, 0);
    const float32x4_t y0 = vmulq_laneq_f32(r1, lo, 1), y1 = vmulq_laneq_f32(r1, hi, 1);
    const float32x4_t z0 = vmulq_laneq_f32(r2, lo, 2), z1 = vmulq_laneq_f32(r2, hi, 2);
    lo = vaddq_f32(vaddq_f32(vaddq_f32(r3, vminq_f32(x0, x1)), vminq_f32(y0, y1)), vminq_f32(z0, z1));
    hi = vaddq_f32(vaddq_f32(vaddq_f32(r3, vmaxq_f32(x0, x1)), vmaxq_f32(y0, y1)), vmaxq_f32(z0, z1));
  }
  const uint32_t half_bits = Word(base, half_at), zero_bits = Word(base, zero_at);
  const float32x4_t zero = vreinterpretq_f32_u32(vdupq_n_u32(zero_bits));
  const float32x4_t c = vmulq_f32(vaddq_f32(hi, lo), vreinterpretq_f32_u32(vdupq_n_u32(half_bits)));  // the centre
  const float32x4_t e = vsubq_f32(hi, c);  // half its size

  // The planes 0-3 and 2-5, each with its a, b, c and d together.
  const uint8_t* const planes = base + Word(base, view) + 320;
  const uint32x4x4_t p0 = vld4q_u32(reinterpret_cast<const uint32_t*>(planes));
  const uint32x4x4_t p1 = vld4q_u32(reinterpret_cast<const uint32_t*>(planes + 32));
  const auto distances = [&](const uint32x4x4_t& p, float32x4_t* d, float32x4_t* r) __attribute__((always_inline)) {
    const float32x4_t pa = Swapped(p.val[0]), pb = Swapped(p.val[1]), pc = Swapped(p.val[2]), pd = Swapped(p.val[3]);
    float32x4_t s = vmulq_laneq_f32(pb, c, 1);
    s = vfmaq_laneq_f32(s, pc, c, 2);
    s = vfmaq_laneq_f32(s, pa, c, 0);
    *d = vaddq_f32(s, pd);
    float32x4_t t = vmulq_laneq_f32(vabsq_f32(pb), e, 1);
    t = vfmaq_laneq_f32(t, vabsq_f32(pc), e, 2);
    *r = vfmaq_laneq_f32(t, vabsq_f32(pa), e, 0);
  };
  float32x4_t d0, r0, d1, r1;
  distances(p0, &d0, &r0);
  distances(p1, &d1, &r1);
  const uint32x4_t outside = vorrq_u32(vcltq_f32(vaddq_f32(d0, r0), zero), vcltq_f32(vaddq_f32(d1, r1), zero));
  const uint32x4_t across = vorrq_u32(vcltq_f32(vsubq_f32(d0, r0), zero), vcltq_f32(vsubq_f32(d1, r1), zero));
  // Both answers in one word: the low half 'outside', the high half 'across'.
  const uint64_t both = vget_lane_u64(
      vreinterpret_u64_u32(vpmax_u32(vpmax_u32(vget_low_u32(outside), vget_high_u32(outside)),
                                     vpmax_u32(vget_low_u32(across), vget_high_u32(across)))),
      0);
  if (uint32_t(both)) return 0;
  return both >> 32 ? 1 : 2;
}
#else
// Never called: the switch below stays off.
uint64_t nfscarbon_frustum_test(const uint8_t*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return 2; }
#endif  // __aarch64__

#ifndef NFSCARBON_FRUSTUM_NATIVE_TEST
#include <rex/cvar.h>

#include "frustum_native.h"

REXCVAR_DEFINE_BOOL(nfscarbon_frustum_test_native, true, "Carbon",
                    "The game's visibility test of a box done natively, four planes at a time (the same answers). "
                    "false = the recompiled code")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

void nfscarbon::frustum_native::Enable() {
#if defined(__aarch64__)
  nfscarbon_frustum_native = REXCVAR_GET(nfscarbon_frustum_test_native);
#endif
}
#endif
