// Direct3D call trace for the deko3d renderer work (docs/deko3d-port.md).
//
// The renderer at Direct3D level (Need for Speed: Most Wanted 2.0.0, after renut_nx_ultimate_base) replaces about
// 26 functions of the game's Direct3D. Carbon links XDK 2.0.4011, between Most Wanted's 2.0.2135 and the base's
// 2.0.5632, so their addresses were found anew in Carbon's own image: by exact signature where the code is the same
// as in the base's tables, and otherwise by the GPU packets each function builds and by its arguments. This file
// confirms them on the console before anything is replaced: with nfscarbon_d3d_trace on, every candidate is wrapped,
// counted, and its first calls are logged with their arguments and return address. The game runs exactly as
// without it (each wrapper calls the original). Off by default.

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>

#include <rex/cvar.h>

#include "../generated/default/nfscarbon_pch.h"

REXCVAR_DEFINE_BOOL(nfscarbon_d3d_trace, false, "Carbon",
                    "Debug: count and log the calls of the Direct3D functions the deko3d renderer will replace "
                    "(the game is not changed)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace {

// USA default.xex addresses (tools/region_sources.py translates them for the other editions).
struct Candidate {
  uint32_t address;
  const char* name;
};

constexpr std::array kCandidates = {
    Candidate{0x826DECF8, "DrawVertices?"},         // dirty state + DRAW_INDX auto index, 4 arguments
    Candidate{0x826DF0E8, "DrawIndexedVertices?"},  // dirty state + DRAW_INDX with indices, 5 arguments
    Candidate{0x826DE220, "BeginVertices?"},        // VertexCount * Stride, DRAW_INDX
    Candidate{0x826DE710, "BeginIndexedVertices?"},  // 8+ arguments, DRAW_INDX with indices
    Candidate{0x826DC320, "InsertCallback"},        // exact signature (XDK 2.0.5632 table)
    Candidate{0x826DCCB8, "D3DResource_Destroy"},   // exact signature (XDK 2.0.6274 table)
    Candidate{0x826E2F90, "D3DSurface_UnlockRect"},  // exact signature (XDK 2.0.5632 table)
    Candidate{0x826EF1B8, "Query_Issue"},           // the sun glare's occlusion query
    Candidate{0x826EF3B8, "Query_GetData"},
    Candidate{0x826DB3D0, "RingSubmit?"},           // INDIRECT_BUFFER
    Candidate{0x826DB748, "Fence?"},                // EVENT_WRITE_SHD
    Candidate{0x826EDEA8, "ZPass?"},                // EVENT_WRITE_ZPD
    Candidate{0x826D63D0, "Tiling A?"},             // SET_BIN_MASK / SET_BIN_SELECT
    Candidate{0x826D6560, "Tiling B?"},             // SET_BIN_MASK / SET_BIN_SELECT + SET_CONSTANT
    Candidate{0x826F4860, "Resolve?"},              // 978 instructions, f1 and r3-r10, 20 callers
    Candidate{0x826F3EB0, "Clear?"},                // 7 callers, above the immediate draws
    Candidate{0x826F3798, "ClearF?"},               // f1 (Z), immediate draw
    Candidate{0x8268EE10, "VdSwap caller A"},       // the return address leads to Direct3D's Swap
    Candidate{0x8268EF30, "VdSwap caller B"},
    Candidate{0x826EB0A8, "shader container?"},     // above the 0x102A1100 container check
};

constexpr size_t kSamples = 4;

struct Stats {
  std::atomic<uint64_t> calls{0};
  std::atomic<uint32_t> logged{0};
};

std::array<Stats, kCandidates.size()> g_stats;
std::mutex g_log_mutex;
std::atomic<int64_t> g_next_report_ns{0};

bool Enabled() {
  static const bool enabled = REXCVAR_GET(nfscarbon_d3d_trace);
  return enabled;
}

int64_t NowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void Report() {
  const int64_t now = NowNs();
  int64_t next = g_next_report_ns.load(std::memory_order_relaxed);
  if (next == 0) {
    g_next_report_ns.compare_exchange_strong(next, now + 10'000'000'000LL);
    return;
  }
  if (now < next || !g_next_report_ns.compare_exchange_strong(next, now + 10'000'000'000LL)) {
    return;
  }
  std::string line;
  for (size_t i = 0; i < kCandidates.size(); ++i) {
    const uint64_t n = g_stats[i].calls.exchange(0, std::memory_order_relaxed);
    if (n) line += fmt::format(" {} {:08X} {};", kCandidates[i].name, kCandidates[i].address, n);
  }
  REXLOG_INFO("[d3d-trace] calls in the last 10 s:{}", line.empty() ? " none" : line);
}

void Trace(size_t index, const PPCContext& ctx) {
  Stats& s = g_stats[index];
  s.calls.fetch_add(1, std::memory_order_relaxed);
  if (s.logged.load(std::memory_order_relaxed) < kSamples) {
    std::lock_guard lock(g_log_mutex);
    if (s.logged.load(std::memory_order_relaxed) < kSamples) {
      s.logged.fetch_add(1, std::memory_order_relaxed);
      REXLOG_INFO(
          "[d3d-trace] {} {:08X} from {:08X}: r3 {:08X} r4 {:08X} r5 {:08X} r6 {:08X} r7 {:08X} r8 {:08X} "
          "r9 {:08X} r10 {:08X} f1 {}",
          kCandidates[index].name, kCandidates[index].address, uint32_t(ctx.lr), ctx.r3.u32, ctx.r4.u32,
          ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32, ctx.f1.f64);
    }
  }
  if (index == 0) Report();  // the draws come every frame
}

constexpr size_t IndexOf(uint32_t address) {
  for (size_t i = 0; i < kCandidates.size(); ++i) {
    if (kCandidates[i].address == address) return i;
  }
  return kCandidates.size();
}

}  // namespace

// The full sub_X name is written at each use: tools/direct_calls.py and tools/region_sources.py look for it.
#define NFSCARBON_D3D_TRACE(name, address)                                            \
  extern "C" void __imp__##name(PPCContext& __restrict ctx, uint8_t* base);           \
  extern "C" REX_FUNC(name) {                                                         \
    static_assert(IndexOf(address) < kCandidates.size(), "not in kCandidates");       \
    if (Enabled()) Trace(IndexOf(address), ctx);                                      \
    __imp__##name(ctx, base);                                                         \
  }

NFSCARBON_D3D_TRACE(sub_826DECF8, 0x826DECF8)
NFSCARBON_D3D_TRACE(sub_826DF0E8, 0x826DF0E8)
NFSCARBON_D3D_TRACE(sub_826DE220, 0x826DE220)
NFSCARBON_D3D_TRACE(sub_826DE710, 0x826DE710)
NFSCARBON_D3D_TRACE(sub_826DC320, 0x826DC320)
NFSCARBON_D3D_TRACE(sub_826DCCB8, 0x826DCCB8)
NFSCARBON_D3D_TRACE(sub_826E2F90, 0x826E2F90)
NFSCARBON_D3D_TRACE(sub_826EF1B8, 0x826EF1B8)
NFSCARBON_D3D_TRACE(sub_826EF3B8, 0x826EF3B8)
NFSCARBON_D3D_TRACE(sub_826DB3D0, 0x826DB3D0)
NFSCARBON_D3D_TRACE(sub_826DB748, 0x826DB748)
NFSCARBON_D3D_TRACE(sub_826EDEA8, 0x826EDEA8)
NFSCARBON_D3D_TRACE(sub_826D63D0, 0x826D63D0)
NFSCARBON_D3D_TRACE(sub_826D6560, 0x826D6560)
NFSCARBON_D3D_TRACE(sub_826F4860, 0x826F4860)
NFSCARBON_D3D_TRACE(sub_826F3EB0, 0x826F3EB0)
NFSCARBON_D3D_TRACE(sub_826F3798, 0x826F3798)
NFSCARBON_D3D_TRACE(sub_8268EE10, 0x8268EE10)
NFSCARBON_D3D_TRACE(sub_8268EF30, 0x8268EF30)
NFSCARBON_D3D_TRACE(sub_826EB0A8, 0x826EB0A8)
