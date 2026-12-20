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
    // Confirmed by the first trace (2026-12-20): arguments and call counts match.
    Candidate{0x826DECF8, "DrawVertices"},          // (dev, prim, start, count)
    Candidate{0x826DF0E8, "DrawIndexedVertices"},   // (dev, prim, base, start, count), ~2000 per race frame
    Candidate{0x826DE220, "BeginVertices"},         // (dev, prim, count, stride)
    Candidate{0x826F3EB0, "ClearF"},                // (dev, flags, rect, color, f1 Z, stencil)
    Candidate{0x826F4860, "Resolve"},               // (dev, flags, src rect, dest texture, point, level, slice, color, f1 Z)
    Candidate{0x826DC320, "InsertCallback"},
    Candidate{0x826DCCB8, "D3DResource_Destroy"},
    Candidate{0x826E2F90, "D3DSurface_UnlockRect"},
    Candidate{0x826DB3D0, "RingSubmit"},
    Candidate{0x826DB748, "Fence"},
    Candidate{0x826D63D0, "Tiling A"},              // 1280x368 tiles: the scene is drawn in two parts
    Candidate{0x826D6560, "Tiling B"},
    // Confirmed by the second trace (2026-12-20).
    Candidate{0x826DD0B8, "UnlockRect inner"},      // D3DSurface_UnlockRect ends here, same call count
    Candidate{0x826E3A28, "Swap"},                  // calls VdSwap (the kernel saw it return there); (dev, front buffer)
    Candidate{0x826E2C80, "CreateTexture"},         // (w, h, levels, usage, ?, format)
    // Third round.
    Candidate{0x826E5498, "CreatePixelShader?"},    // object type 7, microcode at +0x18, header copied to +0x28
    Candidate{0x826E5900, "CreateVertexShader?"},   // object of 0x368, microcode at +0x20, header at +0x368
    Candidate{0x826E5D38, "CreateVertexDeclaration?"},  // element list ending at stream 0xFF, 0x38 + n*0xC
    Candidate{0x826E0250, "CBlocker_Check?"},       // spin loop with the 5000 ms hang check
    Candidate{0x826E3510, "SyncToPresentationInterval?"},  // queues a GPU interrupt, two game callers
    Candidate{0x826DBF18, "interrupt writer?"},     // shared by InsertCallback and the one above
    Candidate{0x826F19A8, "BeginTiling?"},          // the ClearF and Tiling A calls of the second run came from here
    Candidate{0x826F1F08, "EndTiling?"},            // the per-tile Resolve and InsertCallback calls came from here
    Candidate{0x826F23C0, "BeginZPass?"},
    Candidate{0x826F2650, "EndZPass?"},
    Candidate{0x826FCDE8, "FlushState part?"},      // called by every draw before its packet
    Candidate{0x826DE6C8, "BeginIndexedVertices?"}, // three game callers
    Candidate{0x826FFD38, "CreateDevice?"},
    Candidate{0x826DC488, "device setup?"},
    Candidate{0x826E3098, "SetRenderTarget?"},
    Candidate{0x826EEE08, "CreateQuery?"},
    Candidate{0x826EF018, "Query 3?"},
    Candidate{0x826EF1B8, "Query_Issue?"},          // the sun glare's occlusion query (not called in either run yet)
    Candidate{0x826EF3B8, "Query_GetData?"},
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
NFSCARBON_D3D_TRACE(sub_826F3EB0, 0x826F3EB0)
NFSCARBON_D3D_TRACE(sub_826F4860, 0x826F4860)
NFSCARBON_D3D_TRACE(sub_826DC320, 0x826DC320)
NFSCARBON_D3D_TRACE(sub_826DCCB8, 0x826DCCB8)
NFSCARBON_D3D_TRACE(sub_826E2F90, 0x826E2F90)
NFSCARBON_D3D_TRACE(sub_826DB3D0, 0x826DB3D0)
NFSCARBON_D3D_TRACE(sub_826DB748, 0x826DB748)
NFSCARBON_D3D_TRACE(sub_826D63D0, 0x826D63D0)
NFSCARBON_D3D_TRACE(sub_826D6560, 0x826D6560)
NFSCARBON_D3D_TRACE(sub_826DD0B8, 0x826DD0B8)
NFSCARBON_D3D_TRACE(sub_826E3A28, 0x826E3A28)
NFSCARBON_D3D_TRACE(sub_826E2C80, 0x826E2C80)
NFSCARBON_D3D_TRACE(sub_826E5498, 0x826E5498)
NFSCARBON_D3D_TRACE(sub_826E5900, 0x826E5900)
NFSCARBON_D3D_TRACE(sub_826E5D38, 0x826E5D38)
NFSCARBON_D3D_TRACE(sub_826E0250, 0x826E0250)
NFSCARBON_D3D_TRACE(sub_826E3510, 0x826E3510)
NFSCARBON_D3D_TRACE(sub_826DBF18, 0x826DBF18)
NFSCARBON_D3D_TRACE(sub_826F19A8, 0x826F19A8)
NFSCARBON_D3D_TRACE(sub_826F1F08, 0x826F1F08)
NFSCARBON_D3D_TRACE(sub_826F23C0, 0x826F23C0)
NFSCARBON_D3D_TRACE(sub_826F2650, 0x826F2650)
NFSCARBON_D3D_TRACE(sub_826FCDE8, 0x826FCDE8)
NFSCARBON_D3D_TRACE(sub_826DE6C8, 0x826DE6C8)
NFSCARBON_D3D_TRACE(sub_826FFD38, 0x826FFD38)
NFSCARBON_D3D_TRACE(sub_826DC488, 0x826DC488)
NFSCARBON_D3D_TRACE(sub_826E3098, 0x826E3098)
NFSCARBON_D3D_TRACE(sub_826EEE08, 0x826EEE08)
NFSCARBON_D3D_TRACE(sub_826EF018, 0x826EF018)
NFSCARBON_D3D_TRACE(sub_826EF1B8, 0x826EF1B8)
NFSCARBON_D3D_TRACE(sub_826EF3B8, 0x826EF3B8)
