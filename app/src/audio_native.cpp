// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: native versions of the hottest loops of the game's audio server (RWAudioCore Dac).
//
// In Race Wars the server needs ~5.2 ms of CPU for each 5.33 ms packet of sound and falls behind: the
// output gets only 1,200-1,500 of its 1,880 packets per 10 s (slow, crackling sound). Stack sampling
// (session 22) puts these three loops at the top of the server's own time. The recompiled versions
// load and store every float through guest memory, one PowerPC instruction at a time; these do the same
// arithmetic, in the same order and with the same roundings, on registers (and NEON for the gain sum).
// nfsmw-nx did the same for Most Wanted's engine (nfsmw_audio_remuestreo.cpp, nfsmw_audio_filtro.cpp,
// nfsmw_audio_suma.cpp): -17.5 % CPU for its audio server, zero differences over 159 million samples.
//
// Guest floats are big-endian: every load and store swaps bytes.
//
//   sub_826CD8D0  gain sum: dst[i] += src[i] * gain. Aligned blocks of 64 use VMX (multiply, then add:
//                 two roundings); anything else the scalar loop (fmadds: one rounding).
//   sub_826C8BB0  one-pole filter: y = s * b + a * y (fmuls then fmadds), only when it has no
//                 sub-filter (+8 == 0); with one it calls the recompiled function as before.
//   sub_826D15D0  linear resampler, 16.16 position: out = s0 + (s1 - s0) * (frac * k).
//   sub_826CB1D8  the same resampler with a 32-bit step (the server's biggest single item).
//   sub_826BEB68  16-bit samples to float.
//   sub_826D1FC0  ramped gain sum of a 256-sample block (a voice whose volume changes): the first 64
//                 samples with a per-sample gain ramp, the other 192 at the final gain. VMX in the game
//                 (vmaddfp = multiply then add, two roundings), here the same lane-wise operations on
//                 registers instead of through the PPC context.
//   sub_826D1678  the same ramp written instead of added: dst[i] = src[i] * gain (6 % of the mixer's time in
//                 crowded races).
//   sub_826CCA20  biquad over 256-sample blocks of up to 6 channels (the per-voice filter):
//                 y = x*c8 + x1*c12 + x2*c16 - y1*c0 - y2*c4, each step a double fma rounded to single,
//                 in the game's order (it differs for the first two samples); a 1e-18 guard is added
//                 from the third sample on. Runs on registers only when outputs overlap nothing it
//                 reads; otherwise the recompiled function runs.
//   sub_826A8068  the voice parameter graph's interpreter (node functions stay recompiled), with an
//                 optional per-node-function measurement.
//   sub_826CD528  scale: dst[i] = src[i] * gain. Aligned blocks of 64 use VMX (flush to zero), anything
//                 else the scalar fmuls loop.
//   sub_822B6A50  4-bit ADPCM block decoder (19 bytes -> 32 samples): two-tap predictor, each step a
//                 double fma rounded to single in the game's order, then float -> int16 with saturation.
//   sub_826B56A8  sample unpack, mode 1 (big-endian int16 to float * 2^-15), from zofo007's
//                 NFS-Carbon-NX (src/audio_unpack_fast.h, GPL-3.0); other modes run the recompiled code.
//
// nfscarbon_audio_native = false puts the recompiled code back without a new NRO.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <cstdint>
#include <cstring>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/platform.h>

#if defined(__aarch64__)
#include <arm_neon.h>
#endif
#include <simde/x86/ssse3.h>

#ifndef NFSCARBON_AUDIO_NATIVE_TEST
#include "../generated/default/nfscarbon_pch.h"

REXCVAR_DEFINE_BOOL(nfscarbon_audio_native, true, "Carbon",
                    "Native versions of the three hottest loops of the game's audio server (gain sum, "
                    "filter, resampler). false = the recompiled code");
#endif

namespace nfscarbon::audio_native {

inline uint32_t Load32(const uint8_t* base, uint32_t address) {
  uint32_t v;
  std::memcpy(&v, base + address, 4);
  return __builtin_bswap32(v);
}
inline void Store32(uint8_t* base, uint32_t address, uint32_t value) {
  value = __builtin_bswap32(value);
  std::memcpy(base + address, &value, 4);
}
inline float LoadF(const uint8_t* base, uint32_t address) {
  const uint32_t v = Load32(base, address);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
inline void StoreF(uint8_t* base, uint32_t address, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  Store32(base, address, v);
}
// Keeps the compiler from fusing a rounded product into a later add (fp-contract).
inline float Rounded(float x) {
#if defined(__aarch64__)
  asm volatile("" : "+w"(x));
#else
  asm volatile("" : "+x"(x));
#endif
  return x;
}

// sub_826CD8D0(r3 = dst, r4 = src, r6 = count, f1 = gain).
void GainSum(uint8_t* base, uint32_t dst, uint32_t src, uint32_t count, float gain) {
  if (((dst | src) & 127) == 0 && (count & 63) == 0) {
    // VMX path: vmulfp then vaddfp, 32 floats per iteration.
    const uint32_t n = count;
#if defined(__aarch64__)
    const float32x4_t g = vdupq_n_f32(gain);
    for (uint32_t i = 0; i < n; i += 4) {
      uint8_t* d = base + dst + i * 4;
      const uint8_t* s = base + src + i * 4;
      const float32x4_t sv = vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(s)));
      const float32x4_t dv = vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(d)));
      float32x4_t m = vmulq_f32(g, sv);
      asm volatile("" : "+w"(m));  // vmulfp and vaddfp round separately: no fused multiply-add
      const float32x4_t r = vaddq_f32(m, dv);
      vst1q_u8(d, vrev32q_u8(vreinterpretq_u8_f32(r)));
    }
#else
    for (uint32_t i = 0; i < n; ++i) {
      const float p = Rounded(gain * LoadF(base, src + i * 4));
      StoreF(base, dst + i * 4, p + LoadF(base, dst + i * 4));
    }
#endif
    return;
  }
  // Scalar path: fmadds f0 = src * gain + dst.
  for (uint32_t i = 0; i < count; ++i) {
    StoreF(base, dst + i * 4, std::fmaf(LoadF(base, src + i * 4), gain, LoadF(base, dst + i * 4)));
  }
}

// The loop of sub_826C8BB0 (r3 = filter, r4 = count, r5 = src, r6 = dst), filter without sub-filter.
void OnePole(uint8_t* base, uint32_t filter, int32_t count, uint32_t src, uint32_t dst) {
  if (count <= 0) {
    return;
  }
  float y = LoadF(base, filter + 28);
  const float a = LoadF(base, filter + 32);
  const float b = LoadF(base, filter + 36);
  for (int32_t i = 0; i < count; ++i) {
    const float ay = Rounded(a * y);                       // fmuls f0,f13,f0
    y = std::fmaf(LoadF(base, src + 4 * i), b, ay);        // fmadds f0,f13,f12,f0
    StoreF(base, dst + 4 * i, y);
  }
  StoreF(base, filter + 28, y);
}

// sub_826D15D0(r3 = count, r4 = src, r5 = dst, r6 = &index, r7 = &position, r8/r9 = step), k at 0x820C7E18.
// Returns the step (r3 when the recompiled function returns).
uint32_t Resample(uint8_t* base, int32_t count, uint32_t src, uint32_t dst, uint32_t index_ptr,
                  uint32_t pos_ptr, uint32_t r8, uint32_t r9) {
  const uint32_t step = ((r8 << 16) & 0xFFFF0000u) | ((r9 >> 16) & 0xFFFFu);
  uint32_t frac = Load32(base, pos_ptr) >> 16;  // lhz: the upper half of the word
  if (count > 0) {
    const float k = LoadF(base, 0x820C7E18u);
    uint32_t index = Load32(base, index_ptr);
    for (int32_t i = 0; i < count; ++i) {
      const uint32_t at = index * 4 + src;
      const float s0 = LoadF(base, at);
      const float d = Rounded(LoadF(base, at + 4) - s0);   // fsubs
      const float t = Rounded(float(frac) * k);            // fcfid + frsp (exact) and fmuls
      StoreF(base, dst + 4 * i, std::fmaf(d, t, s0));      // fmadds
      const uint32_t moved = frac + step;
      index += moved >> 16;
      frac = moved & 0xFFFFu;
    }
    Store32(base, index_ptr, index);
  }
  Store32(base, pos_ptr, (frac & 0xFFFFu) << 16);
  return step;
}

// sub_826CB1D8: the same linear resampler with a plain 32-bit step (r4 = count, r5 = src, r6 = dst,
// r7 = &index, r8 = &position, r9 = step). The biggest single item of the server in Race Wars (stack
// sampling, session 22; LTO inlines it into its caller sub_826CB350). Returns the new r3 (dst + 4 * count
// when count > 0, otherwise the old r3).
uint32_t Resample32(uint8_t* base, uint32_t r3, int32_t count, uint32_t src, uint32_t dst,
                    uint32_t index_ptr, uint32_t pos_ptr, uint32_t step) {
  uint32_t index = Load32(base, index_ptr);
  uint32_t frac = Load32(base, pos_ptr) >> 16;  // lhz
  if (count > 0) {
    const float k = LoadF(base, 0x820C7E18u);
    for (int32_t i = 0; i < count; ++i) {
      const uint32_t at = index * 4 + src;
      const float s0 = LoadF(base, at);
      const float d = Rounded(LoadF(base, at + 4) - s0);
      const float t = Rounded(float(frac) * k);
      StoreF(base, dst + 4 * i, std::fmaf(d, t, s0));
      const uint32_t moved = frac + step;
      index += (moved >> 16) & 0xFFFFu;
      frac = moved & 0xFFFFu;
    }
    r3 = dst + 4 * uint32_t(count);
  }
  Store32(base, index_ptr, index);
  Store32(base, pos_ptr, (frac << 16) & 0xFFFF0000u);
  return r3;
}

// sub_826BEB68: 16-bit samples to float (r3 = count, r4 = src, r5 = dst).
void Int16ToFloat(uint8_t* base, int32_t count, uint32_t src, uint32_t dst) {
  for (int32_t i = 0; i < count; ++i) {
    uint16_t v;
    std::memcpy(&v, base + src + 2 * i, 2);
    StoreF(base, dst + 4 * i, float(int16_t(__builtin_bswap16(v))));
  }
}


// ---- sub_826D1FC0 -------------------------------------------------------------------------------
// r3 = dst, r4 = src (both 256 floats, 16-byte aligned blocks), f1 = start gain, f2 = gain change,
// r1 = stack (the game builds two vectors in the red zone below it; written the same way here).
// Lanes are kept in guest order (one bswap per float) instead of the recompiled code's full 16-byte
// reverse: every operation is lane-wise, so the results are the same.
namespace ramp {
inline simde__m128 LoadV(const uint8_t* base, uint32_t address) {
  const simde__m128i swap = simde_mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
  const simde__m128i v = simde_mm_loadu_si128(reinterpret_cast<const simde__m128i*>(base + (address & ~0xFu)));
  return simde_mm_castsi128_ps(simde_mm_shuffle_epi8(v, swap));
}
inline void StoreV(uint8_t* base, uint32_t address, simde__m128 f) {
  const simde__m128i swap = simde_mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
  simde_mm_storeu_si128(reinterpret_cast<simde__m128i*>(base + (address & ~0xFu)),
                        simde_mm_shuffle_epi8(simde_mm_castps_si128(f), swap));
}
// vmulfp then a separate rounding: never contracted into an FMA.
inline simde__m128 Mul(simde__m128 a, simde__m128 b) {
  simde__m128 m = simde_mm_mul_ps(a, b);
#if defined(__aarch64__)
  asm volatile("" : "+w"(m));
#else
  asm volatile("" : "+x"(m));
#endif
  return m;
}
inline simde__m128 Add(simde__m128 a, simde__m128 b) { return simde_mm_add_ps(a, b); }
}  // namespace ramp

struct RampScalars {
  float f11, inc, f10, l2, l3;
};
// The scalar part (FPU, no flush to zero).
inline RampScalars RampPrepare(const uint8_t* base, float f1, float f2) {
  // As the recompiled code computes them: in double, then rounded to single.
  const double d1 = f1, d2 = f2;
  RampScalars r;
  r.f11 = float(std::fma(d2, double(LoadF(base, uint32_t(-2113601536 + -5020))), d1));  // fmadds f11,f2,f13,f1
  r.inc = float(d2 * double(LoadF(base, uint32_t(-2113536000 + 11292))));               // fmuls f0,f2,f0
  r.f10 = float(d1 + d2);                                                               // fadds f10,f1,f2
  const uint32_t k = uint32_t(-2113536000 + 14732);
  r.l2 = float(std::fma(d2, double(LoadF(base, k + uint32_t(-22376))), d1));            // fmadds f0,f2,f13,f1
  r.l3 = float(std::fma(d2, double(LoadF(base, k)), d1));                               // fmadds f0,f2,f12,f1
  return r;
}
// The vector part (VMX, flush to zero).
inline void RampVectors(uint8_t* base, uint32_t dst, uint32_t src, uint32_t sp, const RampScalars& r) {
  using namespace ramp;
  const uint32_t c = uint32_t(-2113142784);
  const simde__m128 v63 = LoadV(base, c + uint32_t(-16096));
  // Per-vector lane offsets: k = 1..7 of a 128-byte block (v20, v19, ..., v14 in the game).
  const simde__m128 off[8] = {simde_mm_setzero_ps(),          LoadV(base, c + uint32_t(-16208)),
                              LoadV(base, c + uint32_t(-16192)), LoadV(base, c + uint32_t(-16176)),
                              LoadV(base, c + uint32_t(-16160)), LoadV(base, c + uint32_t(-16144)),
                              LoadV(base, c + uint32_t(-16128)), LoadV(base, c + uint32_t(-16112))};
  const simde__m128 v13 = LoadV(base, sp - 80);
  simde__m128 v0 = LoadV(base, sp - 64);
  for (uint32_t blk = 0; blk < 256; blk += 128) {
    simde__m128 g[8];
    g[0] = v0;
    for (int k = 1; k < 8; ++k) g[k] = Add(Mul(off[k], v13), v0);  // vmaddfp
    v0 = Add(Mul(v63, v13), v0);
    for (int k = 0; k < 8; ++k) {
      const uint32_t at = blk + 16 * k;
      StoreV(base, dst + at, Add(Mul(g[k], LoadV(base, src + at)), LoadV(base, dst + at)));
    }
  }
}
inline void RampTail(uint8_t* base, uint32_t dst, uint32_t src, uint32_t sp) {
  using namespace ramp;
  const simde__m128 g = LoadV(base, sp - 64);
  for (uint32_t at = 256; at < 1024; at += 16) {
    StoreV(base, dst + at, Add(Mul(g, LoadV(base, src + at)), LoadV(base, dst + at)));
  }
}
template <typename Ctx>
void RampSumCall(Ctx& ctx, uint8_t* base) {
  const uint32_t dst = ctx.r3.u32, src = ctx.r4.u32, sp = ctx.r1.u32;
  ctx.fpscr.disableFlushMode();
  const RampScalars r = RampPrepare(base, float(ctx.f1.f64), float(ctx.f2.f64));
  for (uint32_t i = 0; i < 4; ++i) StoreF(base, sp - 80 + 4 * i, r.inc);
  StoreF(base, sp - 64, float(ctx.f1.f64));
  StoreF(base, sp - 60, r.f10);
  StoreF(base, sp - 56, r.l2);
  StoreF(base, sp - 52, r.l3);
  ctx.fpscr.enableFlushMode();
  RampVectors(base, dst, src, sp, r);
  ctx.fpscr.disableFlushModeUnconditional();
  for (uint32_t i = 0; i < 4; ++i) StoreF(base, sp - 64 + 4 * i, r.f11);
  ctx.fpscr.enableFlushMode();
  RampTail(base, dst, src, sp);
  // What the recompiled function leaves in the FP registers the caller may still read.
  ctx.f11.f64 = double(r.f11);
  ctx.f10.f64 = double(r.f10);
}
// ---- sub_826D1678 -------------------------------------------------------------------------------
// The same arguments, constants and gains as sub_826D1FC0, but the block is written, not added to: the game clears each
// 128 bytes of dst (dcbzl) after reading the 128 of src. Its vectors come from another table (c - 16336 ...). Nothing it
// leaves in the red zone below r1 is read by anyone. false = a case the game's rounding of addresses would treat
// differently: the recompiled function runs.
template <typename Ctx>
bool TryRampScaleCall(Ctx& ctx, uint8_t* base) {
  using namespace ramp;
  const uint32_t dst = ctx.r3.u32, src = ctx.r4.u32;
  if ((dst & 127) != 0 || (src & 15) != 0) return false;
  const float f1 = float(ctx.f1.f64);
  ctx.fpscr.disableFlushMode();
  const RampScalars r = RampPrepare(base, f1, float(ctx.f2.f64));
  ctx.fpscr.enableFlushMode();
  const uint32_t c = uint32_t(-2113142784);
  const simde__m128 inc = simde_mm_set1_ps(r.inc);
  const simde__m128 step = LoadV(base, c + uint32_t(-16224));
  simde__m128 off[8];
  for (uint32_t k = 1; k < 8; ++k) off[k] = LoadV(base, c + uint32_t(-16352) + 16 * k);
  simde__m128 v0 = simde_mm_setr_ps(f1, r.f10, r.l2, r.l3);
  simde__m128 x[8];
  for (uint32_t at = 0; at < 256; at += 128) {
    for (uint32_t k = 0; k < 8; ++k) x[k] = LoadV(base, src + at + 16 * k);
    StoreV(base, dst + at, Mul(v0, x[0]));
    for (uint32_t k = 1; k < 8; ++k) {
      StoreV(base, dst + at + 16 * k, Mul(Add(Mul(off[k], inc), v0), x[k]));  // vmaddfp, vmulfp128
    }
    v0 = Add(Mul(step, inc), v0);
  }
  const simde__m128 g = simde_mm_set1_ps(r.f11);
  for (uint32_t at = 256; at < 1024; at += 128) {
    for (uint32_t k = 0; k < 8; ++k) x[k] = LoadV(base, src + at + 16 * k);
    for (uint32_t k = 0; k < 8; ++k) StoreV(base, dst + at + 16 * k, Mul(g, x[k]));
  }
  // The FP registers as the recompiled function leaves them.
  const uint32_t k = uint32_t(-2113536000 + 14732);
  ctx.f0.f64 = double(r.f11);
  ctx.f11.f64 = double(r.f10);
  ctx.f12.f64 = double(LoadF(base, k));
  ctx.f13.f64 = double(LoadF(base, k + uint32_t(-22376)));
  return true;
}

// ---- sub_826B56A8, mode 1 ------------------------------------------------------------------------
// Ported from zofo007's NFS-Carbon-NX (src/audio_unpack_fast.h, GPL-3.0). The game reads n1 = r9
// samples at r6 + (r7 & ~1) and n2 = r10 more from r6 (the ring wraps) into one float run at r4.
// int16 * 2^-15 is exact, so the order of operations does not matter. Anything this does not model
// (other modes, a different scale constant, unaligned vector reads, overlap) returns false and the
// recompiled function runs instead.
inline void UnpackS16(const uint8_t* src, uint8_t* dst, uint32_t n) {
  const simde__m128 scale = simde_mm_set1_ps(1.0f / 32768.0f);
  const simde__m128i swap16 = simde_mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
  const simde__m128i swap32 = simde_mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
  uint32_t i = 0;
  for (; i + 8 <= n; i += 8) {
    const simde__m128i h = simde_mm_shuffle_epi8(
        simde_mm_loadu_si128(reinterpret_cast<const simde__m128i*>(src + 2 * size_t(i))), swap16);
    const simde__m128i lo32 = simde_mm_srai_epi32(simde_mm_unpacklo_epi16(h, h), 16);
    const simde__m128i hi32 = simde_mm_srai_epi32(simde_mm_unpackhi_epi16(h, h), 16);
    const simde__m128 lo = simde_mm_mul_ps(simde_mm_cvtepi32_ps(lo32), scale);
    const simde__m128 hi = simde_mm_mul_ps(simde_mm_cvtepi32_ps(hi32), scale);
    simde_mm_storeu_si128(reinterpret_cast<simde__m128i*>(dst + 4 * size_t(i)),
                          simde_mm_shuffle_epi8(simde_mm_castps_si128(lo), swap32));
    simde_mm_storeu_si128(reinterpret_cast<simde__m128i*>(dst + 4 * size_t(i) + 16),
                          simde_mm_shuffle_epi8(simde_mm_castps_si128(hi), swap32));
  }
  for (; i < n; ++i) {
    const int16_t v = int16_t(uint16_t(src[2 * size_t(i)] << 8 | src[2 * size_t(i) + 1]));
    float f = float(v) * (1.0f / 32768.0f);
    uint32_t u;
    std::memcpy(&u, &f, 4);
    u = __builtin_bswap32(u);
    std::memcpy(dst + 4 * size_t(i), &u, 4);
  }
}

template <typename Ctx>
bool TryUnpackMode1(Ctx& ctx, uint8_t* base) {
  if (ctx.r8.u32 != 1) return false;
  const int32_t n1 = ctx.r9.s32, n2 = ctx.r10.s32;
  if (n1 < 0 || n2 < 0 || Load32(base, 0x820C7F24u) != 0x38000000u) return false;  // f0 = 2^-15
  const uint32_t dst = ctx.r4.u32, src2 = ctx.r6.u32, src1 = src2 + (ctx.r7.u32 & ~1u);
  if (n2 >= 16 && (src2 & 15)) return false;  // the original's aligned vector loads would round down
  const uint64_t dst_bytes = 4ull * (uint64_t(n1) + uint64_t(n2));
  const auto one_region = [](uint32_t a, uint64_t len) {
    return len == 0 || ((uint64_t(a) + len - 1) >> 29) == (a >> 29);
  };
  const auto disjoint = [](uint32_t a, uint64_t alen, uint32_t b, uint64_t blen) {
    return alen == 0 || blen == 0 || uint64_t(a) + alen <= b || uint64_t(b) + blen <= a;
  };
  if (!one_region(dst, dst_bytes) || !one_region(src1, 2ull * n1) || !one_region(src2, 2ull * n2) ||
      !disjoint(dst, dst_bytes, src1, 2ull * n1) || !disjoint(dst, dst_bytes, src2, 2ull * n2)) {
    return false;
  }
  Store32(base, ctx.r1.u32 + 44, ctx.r6.u32);
  // The original's FP mode changes, in order (they decide the mode the caller continues in).
  ctx.fpscr.disableFlushMode();
  if ((dst & 0x7F) == 0 && n1 + n2 >= 32) ctx.fpscr.disableFlushMode();
  if (n1 >= 16) ctx.fpscr.enableFlushMode();
  if (n1 >= 16 ? (n1 & 15) != 0 : n1 != 0) ctx.fpscr.disableFlushMode();
  if (n2 >= 16) ctx.fpscr.enableFlushMode();
  if (n2 >= 16 ? (n2 & 15) != 0 : n2 != 0) ctx.fpscr.disableFlushMode();
  if (n1) UnpackS16(base + src1, base + dst, uint32_t(n1));
  if (n2) UnpackS16(base + src2, base + dst + 4 * size_t(n1), uint32_t(n2));
  return true;
}

// ---- sub_826CCA20: biquad ------------------------------------------------------------------------
// r3 = state (x history at +8ch: x[-1], x[-2]; y history at +48+8ch: y[-1], y[-2]), r4 = voice (two
// buffer descriptors at +0x3000C (input) and +0x30010 (output): +4 data, +14 channel stride in floats,
// swapped at the end), r5 = coefficients c0, c4, c8, c12, c16 (by byte offset), r6 = channels.
// Every step is what the recompiled code does: double multiply-add, then rounded to single.
namespace biquad {
inline float Muls(double a, double b) { return Rounded(float(a * b)); }
inline float Madds(double a, double b, double c) { return float(std::fma(a, b, c)); }
inline float Nmsubs(double a, double b, double c) { return float(-std::fma(a, b, -c)); }
inline float Adds(double a, double b) { return float(a + b); }

struct Range {
  uint32_t at, len;
};
inline bool Overlap(const Range& a, const Range& b) {
  return uint64_t(a.at) < uint64_t(b.at) + b.len && uint64_t(b.at) < uint64_t(a.at) + a.len;
}
}  // namespace biquad

constexpr uint32_t kBiquadMaxChannels = 6;

// Returns false (nothing written) when this cannot run on registers with the same result: the
// recompiled code reads back what it wrote, so outputs must not overlap any input, the coefficients,
// the history or each other, and the history must not overlap the inputs.
inline bool Biquad(uint8_t* base, uint32_t state, uint32_t voice, uint32_t coef, uint32_t channels) {
  using namespace biquad;
  if (channels == 0 || channels > kBiquadMaxChannels) return false;
  const uint32_t in_desc = Load32(base, voice + 0x3000C), out_desc = Load32(base, voice + 0x30010);
  const uint32_t in_data = Load32(base, in_desc + 4), out_data = Load32(base, out_desc + 4);
  uint16_t s;
  std::memcpy(&s, base + in_desc + 14, 2);
  const uint32_t in_stride = __builtin_bswap16(s);
  std::memcpy(&s, base + out_desc + 14, 2);
  const uint32_t out_stride = __builtin_bswap16(s);

  Range in[kBiquadMaxChannels], out[kBiquadMaxChannels];
  const Range coefs{coef, 20}, hist{state, 48 + 8 * channels};
  const uint32_t region = state >> 29;
  const auto same_region = [region](const Range& r) {
    return (r.at >> 29) == region && ((uint64_t(r.at) + r.len - 1) >> 29) == region;
  };
  if (!same_region(coefs) || !same_region(hist)) return false;
  for (uint32_t ch = 0; ch < channels; ++ch) {
    in[ch] = {in_data + 4 * in_stride * ch, 1024};
    out[ch] = {out_data + 4 * out_stride * ch, 1024};
    if (!same_region(in[ch]) || !same_region(out[ch]) || Overlap(out[ch], coefs) ||
        Overlap(out[ch], hist) || Overlap(in[ch], hist)) {
      return false;
    }
  }
  for (uint32_t a = 0; a < channels; ++a)
    for (uint32_t b = 0; b < channels; ++b)
      if (Overlap(out[a], in[b]) || (a != b && Overlap(out[a], out[b]))) return false;

  const double c0 = LoadF(base, coef + 0), c4 = LoadF(base, coef + 4), c8 = LoadF(base, coef + 8);
  const double c12 = LoadF(base, coef + 12), c16 = LoadF(base, coef + 16);
  const double guard = LoadF(base, 0x820C7F28u);  // 1e-18
  for (uint32_t ch = 0; ch < channels; ++ch) {
    const uint32_t x = in[ch].at, y = out[ch].at, h = state + 8 * ch;
    const double xm1 = LoadF(base, h + 0), xm2 = LoadF(base, h + 4);
    const double ym1 = LoadF(base, h + 48), ym2 = LoadF(base, h + 52);
    const float x0 = LoadF(base, x), x1 = LoadF(base, x + 4);
    float v = Muls(c8, x0);  // fmuls f0,f0,f5
    v = Madds(xm2, c16, v);
    v = Madds(xm1, c12, v);
    v = Nmsubs(ym1, c0, v);
    v = Nmsubs(ym2, c4, v);
    const float y0 = v;
    StoreF(base, y, y0);
    v = Muls(xm1, c16);
    v = Madds(x1, c8, v);
    v = Madds(x0, c12, v);
    v = Nmsubs(c0, y0, v);
    v = Nmsubs(ym1, c4, v);
    StoreF(base, y + 4, v);
    double a2 = x0, a1 = x1, b2 = y0, b1 = v;
    for (uint32_t n = 2; n < 256; ++n) {
      const float xn = LoadF(base, x + 4 * n);
      float r = Muls(a2, c16);
      r = Madds(a1, c12, r);
      r = Madds(xn, c8, r);
      r = Adds(r, guard);
      r = Nmsubs(b1, c0, r);
      r = Nmsubs(b2, c4, r);
      StoreF(base, y + 4 * n, r);
      a2 = a1;
      a1 = xn;
      b2 = b1;
      b1 = r;
    }
    StoreF(base, h + 4, float(a2));   // x[254]
    StoreF(base, h + 0, float(a1));   // x[255]
    StoreF(base, h + 52, float(b2));  // y[254]
    StoreF(base, h + 48, float(b1));  // y[255]
  }
  Store32(base, voice + 0x3000C, out_desc);
  Store32(base, voice + 0x30010, in_desc);
  return true;
}

template <typename Ctx>
bool BiquadCall(Ctx& ctx, uint8_t* base) {
  const uint32_t channels = ctx.r6.u32;
  if (channels == 0 || channels > kBiquadMaxChannels) return false;
  const uint32_t voice = ctx.r4.u32;
  const uint32_t out_desc = Load32(base, voice + 0x30010);
  uint16_t s;
  std::memcpy(&s, base + out_desc + 14, 2);
  const uint32_t out_stride = __builtin_bswap16(s);
  ctx.fpscr.disableFlushMode();
  if (!Biquad(base, ctx.r3.u32, voice, ctx.r5.u32, channels)) return false;
  // What the recompiled function leaves in r3 (lhz r3,14(r9); mullw r3,r3,r10 for the last channel).
  ctx.r3.s64 = int64_t(out_stride) * int64_t(channels - 1);
  return true;
}

// ---- sub_826CD528: scale -------------------------------------------------------------------------
// r3 = dst, r4 = src, r6 = count, f1 = gain. Blocks are done in the game's order (all 8 vectors of a
// 128-byte block loaded before any is stored), so overlapping buffers give the same result.
template <typename Ctx>
bool ScaleCall(Ctx& ctx, uint8_t* base) {
  const uint32_t dst = ctx.r3.u32, src = ctx.r4.u32, count = ctx.r6.u32;
  if (((dst | src) & 127) == 0 && (count & 63) == 0) {
    if (count == 0 || count > (1u << 22)) return false;  // count 0 would loop through memory in the game
    ctx.fpscr.disableFlushMode();
    const float gain = float(ctx.f1.f64);  // stfs f1 (no flush)
    ctx.fpscr.enableFlushMode();           // vmulfp flushes denormals
    const simde__m128 g = simde_mm_set1_ps(gain);
    for (uint32_t at = 0; at < count * 4; at += 128) {
      simde__m128 v[8];
      for (int k = 0; k < 8; ++k) v[k] = ramp::LoadV(base, src + at + 16 * k);
      for (int k = 0; k < 8; ++k) ramp::StoreV(base, dst + at + 16 * k, simde_mm_mul_ps(g, v[k]));
    }
    ctx.r3.u64 = dst + count * 4;
    return true;
  }
  const uint32_t end = dst + (count << 2);
  if (dst >= end) return true;
  ctx.fpscr.disableFlushMode();
  const double gain = ctx.f1.f64;  // fmuls uses the whole register
  const uint32_t delta = src - dst;
  for (uint32_t a = dst; a < end; a += 4) {
    StoreF(base, a, float(double(LoadF(base, a + delta)) * gain));
  }
  return true;
}

// ---- sub_822B6A50: ADPCM block decoder -----------------------------------------------------------
// r3 = decoder (+36 data, +44 block index written, +48 32 floats: 2 history + 30 decoded, +176 the same
// as 32 int16), r4 = block index. A block is 19 bytes: two 12-bit history samples (with the predictor
// and shift numbers in their low nibbles), then 30 nibbles. Each sample is d + p2 * k1 + p1 * k0 as two
// fmadds; which product goes first changes with the position in each group of 10 (as the game does).
constexpr uint32_t kAdpcmTable = 0x82B78BE8u;  // deltas [shift * 16 + nibble]; predictors at -36 and -20
inline bool AdpcmBlock(uint8_t* base, uint32_t state, uint32_t index) {
  using namespace biquad;
  const uint32_t p = Load32(base, state + 36) + 19 * index;
  if (uint64_t(p) < uint64_t(state) + 240 && uint64_t(state) + 44 < uint64_t(p) + 19) return false;
  Store32(base, state + 44, index);
  const uint8_t* b = base + p;
  const auto history = [](uint8_t lo, uint8_t hi) {
    return float(int32_t(int8_t(hi)) * 256 + int32_t(lo & 0xF0));
  };
  float y2 = history(b[0], b[1]), y1 = history(b[2], b[3]);
  StoreF(base, state + 48, y2);
  StoreF(base, state + 52, y1);
  const uint32_t predictor = (b[0] & 0xFu) * 4;
  const double k0 = LoadF(base, kAdpcmTable - 36 + predictor);
  const double k1 = LoadF(base, kAdpcmTable - 20 + predictor);
  const uint32_t deltas = kAdpcmTable + (b[2] & 0xFu) * 64;
  // Positions (in each group of 10) where p1 * k0 is added first.
  constexpr uint32_t kP1First = (1u << 2) | (1u << 4) | (1u << 7) | (1u << 9);
  for (uint32_t s = 0; s < 30; ++s) {
    const uint8_t byte = b[4 + s / 2];
    const double d = LoadF(base, deltas + 4 * ((s & 1) ? (byte & 0xFu) : uint32_t(byte >> 4)));
    float v;
    if (kP1First & (1u << (s % 10))) {
      v = Madds(y1, k0, d);
      v = Madds(y2, k1, v);
    } else {
      v = Madds(y2, k1, d);
      v = Madds(y1, k0, v);
    }
    StoreF(base, state + 56 + 4 * s, v);
    y2 = y1;
    y1 = v;
  }
  // vctsxs (truncate, saturate to int32, NaN -> 0) then vpkswss (saturate to int16).
  for (uint32_t i = 0; i < 32; ++i) {
    const float f = LoadF(base, state + 48 + 4 * i);
    int32_t v = 0;
    if (f == f) v = f >= 32767.0f ? 32767 : f <= -32768.0f ? -32768 : int32_t(f);
    const uint16_t be = __builtin_bswap16(uint16_t(int16_t(v)));
    std::memcpy(base + state + 176 + 2 * i, &be, 2);
  }
  return true;
}

template <typename Ctx>
bool AdpcmCall(Ctx& ctx, uint8_t* base) {
  ctx.fpscr.disableFlushMode();
  if (!AdpcmBlock(base, ctx.r3.u32, ctx.r4.u32)) return false;
  ctx.fpscr.enableFlushModeUnconditional();
  return true;
}

}  // namespace nfscarbon::audio_native

#ifndef NFSCARBON_AUDIO_NATIVE_TEST

// ---- Measurement: where the mixer's time goes (session 23) ---------------------------------------
// Before trying to make the game mix in stereo instead of 5.1, measure how much of the audio server
// is per-output-channel work: sub_826C4BE8 mixes a bus into its output channels (gain sums, one per
// source/destination channel pair, or ramped ones while a volume changes). Every 10 s one line:
// time in the bus mix, in all gain sums and ramps (any caller), and how many output/input channels
// the buses have. Two counter reads per call; nfscarbon_audio_mix_stats = false turns it off.
REXCVAR_DEFINE_BOOL(nfscarbon_audio_mix_stats, true, "Carbon",
                    "Log every 10 s how much of the audio server goes into per-channel mixing");

namespace nfscarbon::audio_native::stats {
inline uint64_t Ticks() {
#if defined(__aarch64__)
  uint64_t t;
  asm volatile("mrs %0, cntpct_el0" : "=r"(t));
  return t;
#else
  return uint64_t(std::chrono::steady_clock::now().time_since_epoch().count()) * 192 / 10000;
#endif
}
struct Counter {
  uint64_t calls = 0, ticks = 0;
};
Counter g_bus, g_gain, g_ramp;
uint32_t g_channels[8][8] = {};  // [output][input] of the buses mixed
uint64_t g_last = 0;

void MaybeReport() {
  const uint64_t now = Ticks();
  if (!g_last) {
    g_last = now;
    return;
  }
  if (now - g_last < 10ull * 19200000ull) return;
  const double secs = double(now - g_last) / 19200000.0;
  auto ms = [](const Counter& c) { return double(c.ticks) / 19200.0; };
  std::string ch;
  for (int o = 0; o < 8; ++o)
    for (int i = 0; i < 8; ++i)
      if (g_channels[o][i]) ch += fmt::format(" {}<-{}:{}", o, i, g_channels[o][i]);
  REXLOG_INFO("[audio] mix in {:.1f} s: bus mix {} calls {:.0f} ms ({:.1f} % of a core) | gain sums {} "
              "calls {:.0f} ms | ramps {} calls {:.0f} ms | bus channels out<-in:calls{}",
              secs, g_bus.calls, ms(g_bus), ms(g_bus) / (secs * 10.0), g_gain.calls, ms(g_gain),
              g_ramp.calls, ms(g_ramp), ch);
  g_bus = g_gain = g_ramp = {};
  std::memset(g_channels, 0, sizeof(g_channels));
  g_last = now;
}
}  // namespace nfscarbon::audio_native::stats

extern "C" void __imp__sub_826C4BE8(PPCContext& __restrict ctx, uint8_t* base);
extern "C" REX_FUNC(sub_826C4BE8) {
  using namespace nfscarbon::audio_native::stats;
  if (!REXCVAR_GET(nfscarbon_audio_mix_stats)) {
    __imp__sub_826C4BE8(ctx, base);
    return;
  }
  const uint8_t out = base[ctx.r3.u32 + 32], in = base[ctx.r3.u32 + 64];
  ++g_channels[out & 7][in & 7];
  const uint64_t t0 = Ticks();
  __imp__sub_826C4BE8(ctx, base);
  g_bus.ticks += Ticks() - t0;
  ++g_bus.calls;
  MaybeReport();
}

// ---- The parameter graph (session 31) -------------------------------------------------------------
// sub_826A8068 runs a voice's graph of small nodes: for each node a byte opcode picks one of ~40 node
// functions from the table at 0x82B69EC8 (called with r3 = the voice's state), then the node's
// connections copy words between slots of the state (or store the node's result, source -1); a 255
// opcode ends the list. At crowded race starts the audio server uses 70-80 % of a core and this loop
// (with the node functions the PGO build inlines into its caller) is its biggest item. Here the same
// loop runs natively, the node functions still recompiled, with an optional measurement of which
// nodes take the time (nfscarbon_audio_graph_stats) to pick the ones worth writing natively.
REXCVAR_DEFINE_BOOL(nfscarbon_audio_graph_stats, false, "Carbon",
                    "Log every 10 s how the audio server's parameter graph spends its time, per node "
                    "function");

namespace nfscarbon::audio_native::graph {
constexpr uint32_t kOpTable = 0x82B69EC8u;
struct Slot {
  uint32_t addr = 0;
  PPCFunc* fn = nullptr;
  uint64_t calls = 0, ticks = 0;
};
Slot g_slots[256];
uint64_t g_runs = 0, g_nodes = 0, g_copies = 0, g_ticks = 0, g_last = 0;

void MaybeReport() {
  using stats::Ticks;
  const uint64_t now = Ticks();
  if (!g_last) {
    g_last = now;
    return;
  }
  if (now - g_last < 10ull * 19200000ull) return;
  const double secs = double(now - g_last) / 19200000.0;
  uint64_t in_nodes = 0;
  int order[256];
  int n = 0;
  for (int i = 0; i < 256; ++i) {
    if (g_slots[i].calls) {
      in_nodes += g_slots[i].ticks;
      order[n++] = i;
    }
  }
  std::sort(order, order + n, [](int a, int b) { return g_slots[a].ticks > g_slots[b].ticks; });
  std::string top;
  for (int k = 0; k < n && k < 12; ++k) {
    const Slot& s = g_slots[order[k]];
    top += fmt::format(" [op {} {:08X}: {} calls {:.1f} ms]", order[k], s.addr, s.calls,
                       double(s.ticks) / 19200.0);
  }
  REXLOG_INFO("[audio] parameter graph in {:.1f} s: {} runs, {} nodes, {} copies, {:.0f} ms ({:.1f} % of a "
              "core), {:.0f} ms of it in node functions | by node function:{}",
              secs, g_runs, g_nodes, g_copies, double(g_ticks) / 19200.0,
              double(g_ticks) / 19200.0 / (secs * 10.0), double(in_nodes) / 19200.0, top);
  for (Slot& s : g_slots) s.calls = s.ticks = 0;
  g_runs = g_nodes = g_copies = g_ticks = 0;
  g_last = now;
}

// sub_826A8068(r3 = node list, r4 = state).
template <bool kMeasure>
void Run(PPCContext& ctx, uint8_t* base) {
  using stats::Ticks;
  const uint64_t t_start = kMeasure ? Ticks() : 0;
  // The guest function keeps r29-r31 (savegprlr_29) and has a 112-byte frame the node functions
  // are called under.
  const uint64_t r29 = ctx.r29.u64, r30 = ctx.r30.u64, r31 = ctx.r31.u64;
  const uint32_t sp = ctx.r1.u32;
  const uint32_t frame = sp - 112;
  Store32(base, frame, sp);
  ctx.r1.u64 = frame;
  uint32_t node = ctx.r3.u32;
  uint32_t state = ctx.r4.u32;
  uint64_t nodes = 0, copies = 0;
  for (uint32_t op = base[node]; op != 255; op = base[node]) {
    Slot& s = g_slots[op];
    const uint32_t target = Load32(base, kOpTable + op * 4);
    if (s.addr != target || !s.fn) [[unlikely]] {
      s.addr = target;
      s.fn = rex::runtime::ResolveIndirectFunction(target);
    }
    ctx.r3.u64 = state;
    if constexpr (kMeasure) {
      const uint64_t t0 = Ticks();
      s.fn(ctx, base);
      s.ticks += Ticks() - t0;
      ++s.calls;
      ++nodes;
    } else {
      s.fn(ctx, base);
    }
    const uint32_t result = ctx.r3.u32;
    uint32_t link = node + 4;
    for (uint32_t i = 0; i < base[node + 1]; ++i, link += 8) {
      const uint32_t src = Load32(base, link);
      const uint32_t dst = Load32(base, link + 4);
      Store32(base, dst + state, src == 0xFFFFFFFFu ? result : Load32(base, src + state));
    }
    if constexpr (kMeasure) copies += base[node + 1];
    node = link + 4;
    state += Load32(base, link);
  }
  ctx.r1.u64 = sp;
  ctx.r29.u64 = r29;
  ctx.r30.u64 = r30;
  ctx.r31.u64 = r31;
  if constexpr (kMeasure) {
    g_ticks += Ticks() - t_start;
    g_nodes += nodes;
    g_copies += copies;
    ++g_runs;
    MaybeReport();
  }
}
}  // namespace nfscarbon::audio_native::graph

extern "C" void __imp__sub_826A8068(PPCContext& __restrict ctx, uint8_t* base);
extern "C" REX_FUNC(sub_826A8068) {
  if (!REXCVAR_GET(nfscarbon_audio_native)) {
    __imp__sub_826A8068(ctx, base);
    return;
  }
  if (REXCVAR_GET(nfscarbon_audio_graph_stats)) {
    nfscarbon::audio_native::graph::Run<true>(ctx, base);
  } else {
    nfscarbon::audio_native::graph::Run<false>(ctx, base);
  }
}

extern "C" void __imp__sub_826CD8D0(PPCContext& __restrict ctx, uint8_t* base);
extern "C" void __imp__sub_826C8BB0(PPCContext& __restrict ctx, uint8_t* base);
extern "C" void __imp__sub_826D15D0(PPCContext& __restrict ctx, uint8_t* base);
extern "C" void __imp__sub_826CB1D8(PPCContext& __restrict ctx, uint8_t* base);
extern "C" void __imp__sub_826BEB68(PPCContext& __restrict ctx, uint8_t* base);

extern "C" REX_FUNC(sub_826CB1D8) {
  if (!REXCVAR_GET(nfscarbon_audio_native)) {
    __imp__sub_826CB1D8(ctx, base);
    return;
  }
  ctx.fpscr.disableFlushMode();
  ctx.r3.u64 = nfscarbon::audio_native::Resample32(base, ctx.r3.u32, ctx.r4.s32, ctx.r5.u32, ctx.r6.u32,
                                                   ctx.r7.u32, ctx.r8.u32, ctx.r9.u32);
}

extern "C" REX_FUNC(sub_826BEB68) {
  if (!REXCVAR_GET(nfscarbon_audio_native)) {
    __imp__sub_826BEB68(ctx, base);
    return;
  }
  ctx.fpscr.disableFlushMode();
  nfscarbon::audio_native::Int16ToFloat(base, ctx.r3.s32, ctx.r4.u32, ctx.r5.u32);
}

extern "C" REX_FUNC(sub_826CD8D0) {
  if (!REXCVAR_GET(nfscarbon_audio_native)) {
    __imp__sub_826CD8D0(ctx, base);
    return;
  }
  // The same flush-to-zero mode as the recompiled code: VMX flushes denormals, scalar FPU does not.
  const uint32_t dst = ctx.r3.u32, src = ctx.r4.u32, count = ctx.r6.u32;
  const float gain = float(ctx.f1.f64);
  if (((dst | src) & 127) == 0 && (count & 63) == 0) {
    ctx.fpscr.enableFlushMode();
  } else {
    ctx.fpscr.disableFlushMode();
  }
  const bool measure = REXCVAR_GET(nfscarbon_audio_mix_stats);
  const uint64_t t0 = measure ? nfscarbon::audio_native::stats::Ticks() : 0;
  nfscarbon::audio_native::GainSum(base, dst, src, count, gain);
  if (measure) {
    nfscarbon::audio_native::stats::g_gain.ticks += nfscarbon::audio_native::stats::Ticks() - t0;
    ++nfscarbon::audio_native::stats::g_gain.calls;
  }
}

extern "C" REX_FUNC(sub_826C8BB0) {
  if (!REXCVAR_GET(nfscarbon_audio_native) ||
      nfscarbon::audio_native::Load32(base, ctx.r3.u32 + 8) != 0) {
    __imp__sub_826C8BB0(ctx, base);
    return;
  }
  const int32_t count = ctx.r4.s32;
  ctx.fpscr.disableFlushMode();
  nfscarbon::audio_native::OnePole(base, ctx.r3.u32, count, ctx.r5.u32, ctx.r6.u32);
  ctx.r3.s64 = count;  // mr r3,r29
}

extern "C" void __imp__sub_826D1FC0(PPCContext& __restrict ctx, uint8_t* base);
extern "C" REX_FUNC(sub_826D1FC0) {
  if (!REXCVAR_GET(nfscarbon_audio_native)) {
    __imp__sub_826D1FC0(ctx, base);
    return;
  }
  const bool measure = REXCVAR_GET(nfscarbon_audio_mix_stats);
  const uint64_t t0 = measure ? nfscarbon::audio_native::stats::Ticks() : 0;
  nfscarbon::audio_native::RampSumCall(ctx, base);
  if (measure) {
    nfscarbon::audio_native::stats::g_ramp.ticks += nfscarbon::audio_native::stats::Ticks() - t0;
    ++nfscarbon::audio_native::stats::g_ramp.calls;
  }
}

extern "C" void __imp__sub_826D1678(PPCContext& __restrict ctx, uint8_t* base);
extern "C" REX_FUNC(sub_826D1678) {
  if (!REXCVAR_GET(nfscarbon_audio_native) || !nfscarbon::audio_native::TryRampScaleCall(ctx, base)) {
    __imp__sub_826D1678(ctx, base);
  }
}

extern "C" void __imp__sub_826B56A8(PPCContext& __restrict ctx, uint8_t* base);
extern "C" REX_FUNC(sub_826B56A8) {
  if (!REXCVAR_GET(nfscarbon_audio_native) || !nfscarbon::audio_native::TryUnpackMode1(ctx, base)) {
    __imp__sub_826B56A8(ctx, base);
  }
}

extern "C" REX_FUNC(sub_826D15D0) {
  if (!REXCVAR_GET(nfscarbon_audio_native)) {
    __imp__sub_826D15D0(ctx, base);
    return;
  }
  ctx.fpscr.disableFlushMode();
  ctx.r3.u64 = nfscarbon::audio_native::Resample(base, ctx.r3.s32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                                 ctx.r7.u32, ctx.r8.u32, ctx.r9.u32);
}

extern "C" void __imp__sub_826CCA20(PPCContext& __restrict ctx, uint8_t* base);
extern "C" REX_FUNC(sub_826CCA20) {
  if (!REXCVAR_GET(nfscarbon_audio_native) || !nfscarbon::audio_native::BiquadCall(ctx, base)) {
    __imp__sub_826CCA20(ctx, base);
  }
}

extern "C" void __imp__sub_826CD528(PPCContext& __restrict ctx, uint8_t* base);
extern "C" REX_FUNC(sub_826CD528) {
  if (!REXCVAR_GET(nfscarbon_audio_native) || !nfscarbon::audio_native::ScaleCall(ctx, base)) {
    __imp__sub_826CD528(ctx, base);
  }
}

extern "C" void __imp__sub_822B6A50(PPCContext& __restrict ctx, uint8_t* base);
extern "C" REX_FUNC(sub_822B6A50) {
  if (!REXCVAR_GET(nfscarbon_audio_native) || !nfscarbon::audio_native::AdpcmCall(ctx, base)) {
    __imp__sub_822B6A50(ctx, base);
  }
}

#endif
