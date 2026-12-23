// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: the frame executor off the audio mixer's core while the mixer works.
//
// Measured (2026-12-23, three races, some 2,200 lists each): no gain worth having. Lists 34.58 ms as before, 34.40 with the
// executor moved away while the mixer works; never on the mixer's core was the worst, 42.6 against 41.2 ms for the slow
// frames and more of them. So 0 is the default and the wait below has another cause.
//
// The idea: in crowded races the executor takes 33-35 ms from the opening of a command list to its end and runs for
// 27 of them: for about 6 ms it is ready without a core. It may use every core but the preparer's, at 0x2B; the audio
// mixer (0x2A) is pinned to core 2 and works 60-80 % of the time there. When the mixer wakes up on the core the executor
// is on, the executor waits until the mixer is done: Horizon moves a waiting thread only to a core with nothing to do,
// not to one that runs something of lower priority (core 1, the render thread, 0x2C).
//
// So the mixer's own thread takes its core out of the executor's mask when it starts a block, which moves the executor
// at once, and puts it back when it goes to sleep: two system calls a block, about 190 blocks a second.
//
// nfscarbon_executor_place: 0 = as before, 1 = that, 2 = the executor never on the mixer's core, 3 = the three take
// turns of two seconds and the log gives the mean frame and the mean list of each.
// Only with a fourth core (process core mask 0xF): with three, core 1 would be the only one left.

#include "executor_place.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/platform.h>

REXCVAR_DEFINE_INT32(nfscarbon_executor_place, 0, "Carbon",
                     "Switch, with four cores: the frame executor and the audio mixer's core. 0 = the executor may wait "
                     "there for the mixer, 1 = moved away while the mixer works, 2 = never on it, 3 = compared in turns "
                     "of two seconds, the result in the log")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

#if REX_PLATFORM_SWITCH

// sdk/src/core/threading_switch.cpp (its header pulls in the SDK's newlib shims).
extern "C" uint32_t RexSwitchCurrentThreadHandle(void);
extern "C" bool RexSwitchSetThreadCores(uint32_t handle, unsigned mask);
extern "C" int RexSwitchCurrentCore(void);
extern "C" unsigned RexSwitchProcessCoreMask(void);

namespace nfscarbon::executor_place {
namespace {

constexpr int64_t kTurnNs = 2'000'000'000, kTurnSkipNs = 250'000'000;
constexpr int64_t kPacedNs = 34'500'000, kPauseNs = 400'000'000;  // shorter frames: paced by the limiter; longer: a pause

std::atomic<uint32_t> g_handle{0};
std::atomic<unsigned> g_mask{0};  // the executor's cores without this file

struct Turn {
  std::atomic<uint64_t> frames{0}, frame_ns{0}, lists{0}, list_ns{0};
};
Turn g_turns[3];
std::atomic<int64_t> g_opened{0};
std::atomic<uint64_t> g_moves{0}, g_refused{0};
std::atomic<uint32_t> g_on[4];  // the core the executor ended its lists on

int64_t NowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

int Place(int64_t now) {
  static const int place = REXCVAR_GET(nfscarbon_executor_place);
  return place == 3 ? int((now / kTurnNs) % 3) : place;
}

}  // namespace

void SetExecutor(unsigned mask) {
  if ((RexSwitchProcessCoreMask() & 8u) == 0) {
    return;
  }
  g_mask.store(mask, std::memory_order_relaxed);
  g_handle.store(RexSwitchCurrentThreadHandle(), std::memory_order_release);
}

// (this thread alone changes the executor's mask from here on)
[[gnu::noinline]] void Mixer(bool busy) {
  const uint32_t handle = g_handle.load(std::memory_order_acquire);
  if (handle == 0) {
    return;
  }
  const unsigned all = g_mask.load(std::memory_order_relaxed);
  static const unsigned without = all & ~(1u << (RexSwitchCurrentCore() & 3));  // the mixer is pinned
  static unsigned last = all;
  if (without == 0) {
    return;
  }
  const int place = Place(NowNs());
  const unsigned want = place == 2 || (place == 1 && busy) ? without : all;
  if (want == last) {
    return;
  }
  last = want;
  if (RexSwitchSetThreadCores(handle, want)) {
    g_moves.fetch_add(1, std::memory_order_relaxed);
  } else {
    g_refused.fetch_add(1, std::memory_order_relaxed);
  }
}

[[gnu::noinline]] void ListOpened() {
  const int64_t now = NowNs();
  const int64_t before = g_opened.exchange(now, std::memory_order_relaxed);
  if (g_handle.load(std::memory_order_relaxed) == 0) {
    return;
  }
  const int64_t frame = now - before;
  if (frame < kPacedNs || frame > kPauseNs || now % kTurnNs - frame < kTurnSkipNs) {
    return;
  }
  Turn& t = g_turns[Place(now)];
  t.frames.fetch_add(1, std::memory_order_relaxed);
  t.frame_ns.fetch_add(uint64_t(frame), std::memory_order_relaxed);
}

[[gnu::noinline]] void ListDone() {
  if (g_handle.load(std::memory_order_relaxed) == 0) {
    return;
  }
  const int64_t now = NowNs();
  const int64_t list = now - g_opened.load(std::memory_order_relaxed);
  g_on[RexSwitchCurrentCore() & 3].fetch_add(1, std::memory_order_relaxed);
  if (list < 20'000'000 || list > kPauseNs || now % kTurnNs - list < kTurnSkipNs) {
    return;  // (menus and short lists say nothing)
  }
  Turn& t = g_turns[Place(now)];
  t.lists.fetch_add(1, std::memory_order_relaxed);
  t.list_ns.fetch_add(uint64_t(list), std::memory_order_relaxed);
}

[[gnu::noinline]] void Report() {
  if (g_handle.load(std::memory_order_relaxed) == 0) {
    return;
  }
  static const char* const kNames[3] = {"as before", "away while the mixer works", "never on its core"};
  std::string text;
  for (int i = 0; i < 3; ++i) {
    const Turn& t = g_turns[i];
    const uint64_t f = t.frames.load(std::memory_order_relaxed), l = t.lists.load(std::memory_order_relaxed);
    text += fmt::format("{}{}: {} frames over 34.5 ms, mean {:.2f} ms, {} lists, mean {:.2f} ms", i ? "; " : "", kNames[i],
                        f, f ? double(t.frame_ns.load(std::memory_order_relaxed)) / double(f) / 1e6 : 0.0, l,
                        l ? double(t.list_ns.load(std::memory_order_relaxed)) / double(l) / 1e6 : 0.0);
  }
  uint32_t on[4], sum = 0;
  for (int i = 0; i < 4; ++i) {
    sum += on[i] = g_on[i].exchange(0, std::memory_order_relaxed);
  }
  const double pct = sum ? 100.0 / sum : 0.0;
  REXLOG_INFO("[executor] since the start (nfscarbon_executor_place {}): {} | its lists of the last 10 s ended on cores "
              "0/1/2/3: {:.0f}/{:.0f}/{:.0f}/{:.0f} %; {} moves, {} refused",
              REXCVAR_GET(nfscarbon_executor_place), text, on[0] * pct, on[1] * pct, on[2] * pct, on[3] * pct,
              g_moves.exchange(0, std::memory_order_relaxed), g_refused.load(std::memory_order_relaxed));
}

}  // namespace nfscarbon::executor_place

#else

namespace nfscarbon::executor_place {
void SetExecutor(unsigned) {}
void Mixer(bool) {}
void ListOpened() {}
void ListDone() {}
void Report() {}
}  // namespace nfscarbon::executor_place

#endif
