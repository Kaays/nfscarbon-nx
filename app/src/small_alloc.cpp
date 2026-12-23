// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: the program's small C++ allocations from free lists of each thread (Switch only).
//
// From nfsmw-nx's app/src/blur_small_alloc.cpp (StevensND; made in blur-nx, where it gave 30.56 fps against 29.88).
// Every operator new and delete goes through newlib's one malloc with one lock for the whole program. In this game the
// render execution thread spent about 4 % of its time there (console stack sampling, 2026-12-23: a draw's indices and
// its deferred capture are one allocation each), next to the render thread, which frees them.
//
// Requests up to 512 bytes come from ten size classes carved out of one arena, each thread keeping its own free lists:
// no lock on the way in or out except when a list is refilled or handed back (128 blocks at a time). Everything larger
// than the largest class, everything allocated before the arena exists and everything once it is used up is the system
// allocator's; delete tells the two apart by the arena's address range, which is exact. The aligned forms of new stay
// the library's.
//
// nfscarbon-nx: five more classes, 1 to 16 KB. The second console sampling showed 3.4 % of the render execution thread
// on a single load of _malloc_r: newlib walking its list of free pieces for the dozen 13 KB copies of the device (and a
// few index copies) that a frame allocates, about 70 us each. These classes may take up to 5/8 of the arena.
//
// A block of the arena given to free instead of delete would be an error in the caller (C++ forbids it) that the system
// allocator tolerated. nfscarbon_small_alloc_mb = 0 turns all of it off.

#include "small_alloc.h"

#include <rex/cvar.h>
#include <rex/logging.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <new>

REXCVAR_DEFINE_INT32(nfscarbon_small_alloc_mb, 64, "Carbon",
                     "Switch: MB for the program's small C++ allocations (up to 16 KB), from free lists of each "
                     "thread instead of the system allocator's lock. 0 = the system allocator for all")
    .range(0, 256)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

#if defined(__SWITCH__)

namespace {

constexpr uint32_t kClasses = 15;
constexpr uint32_t kFirstLarge = 10;  // the classes from 1 KB on
constexpr uint32_t kSize[kClasses] = {16, 32, 48, 64, 96, 128, 192, 256, 384, 512, 1024, 2048, 4096, 8192, 16384};
constexpr size_t kMaxSmall = 16384;
// Blocks moved between a thread and the global lists at a time; above this many free blocks of a class a thread hands
// half back.
constexpr uint32_t kBatch[kClasses] = {128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 32, 16, 8, 4, 4};
constexpr size_t kPiece = 64 * 1024;  // the arena is carved in pieces of this size, one class each
constexpr size_t kMaxArena = size_t(1024) << 20;

inline uint32_t ClassOf(size_t n) {  // n in 1..16384
  if (n > 512) return 32u - uint32_t(__builtin_clz(uint32_t(n - 1)));  // 10: up to 1024, ... 14: up to 16384
  if (n <= 64) return uint32_t((n - 1) >> 4);  // 16, 32, 48, 64
  if (n <= 128) return n <= 96 ? 4u : 5u;
  if (n <= 256) return n <= 192 ? 6u : 7u;
  return n <= 384 ? 8u : 9u;
}

struct Node {
  Node* next;
};

// The arena [g_begin, g_end): set once by Enable (g_end first, then g_begin with release).
std::atomic<uint8_t*> g_begin{nullptr};
std::atomic<uint8_t*> g_end{nullptr};
// Each piece's class, written under the global lock when the piece is carved, before any of its blocks is handed out
// (a thread that deletes a block got it through the program's own synchronisation with the one that allocated it).
uint8_t g_piece_class[kMaxArena / kPiece];

struct Global {
  std::mutex mutex;
  Node* free[kClasses] = {};
  uint8_t* carve = nullptr;          // the next uncarved piece
  uint8_t* cursor[kClasses] = {};    // the current piece of each class: its next block and its end
  uint8_t* limit[kClasses] = {};
  uint8_t* large_end = nullptr;      // the classes from kFirstLarge carve no piece past this
  uint64_t exhausted = 0;
};
Global& G() {
  static Global g;  // a function-local static: ready at the first new (static constructors included), never destroyed
  return g;
}

struct Cache {
  Node* free[kClasses] = {};
  uint32_t count[kClasses] = {};
  ~Cache();
};
thread_local Cache t_cache;

// Up to kBatch[c] blocks of class c into the thread's list; the caller holds the global lock.
void Refill(Global& g, Cache& tc, uint32_t c) {
  uint32_t got = 0;
  while (got < kBatch[c] && g.free[c]) {
    Node* n = g.free[c];
    g.free[c] = n->next;
    n->next = tc.free[c];
    tc.free[c] = n;
    ++got;
  }
  const uint32_t size = kSize[c];
  uint8_t* const begin = g_begin.load(std::memory_order_relaxed);
  uint8_t* const end = c >= kFirstLarge ? g.large_end : g_end.load(std::memory_order_relaxed);
  while (got < kBatch[c]) {
    if (!g.cursor[c] || g.cursor[c] + size > g.limit[c]) {
      if (!g.carve || g.carve + kPiece > end) {
        ++g.exhausted;
        break;
      }
      g_piece_class[size_t(g.carve - begin) / kPiece] = uint8_t(c);
      g.cursor[c] = g.carve;
      g.limit[c] = g.carve + kPiece;
      g.carve += kPiece;
    }
    Node* n = reinterpret_cast<Node*>(g.cursor[c]);
    g.cursor[c] += size;
    n->next = tc.free[c];
    tc.free[c] = n;
    ++got;
  }
  tc.count[c] += got;
}

// The thread's blocks of class c down to 'keep', back to the global list.
void Release(Cache& tc, uint32_t c, uint32_t keep) {
  Global& g = G();
  std::lock_guard lock(g.mutex);
  while (tc.count[c] > keep) {
    Node* n = tc.free[c];
    tc.free[c] = n->next;
    --tc.count[c];
    n->next = g.free[c];
    g.free[c] = n;
  }
}

Cache::~Cache() {
  for (uint32_t c = 0; c < kClasses; ++c)
    if (count[c]) Release(*this, c, 0);
}

[[gnu::always_inline]] inline void* SmallNew(size_t n) {
  if (n - 1 < kMaxSmall && g_begin.load(std::memory_order_acquire)) [[likely]] {
    const uint32_t c = ClassOf(n);
    Cache& tc = t_cache;
    if (!tc.free[c]) [[unlikely]] {
      Global& g = G();
      std::lock_guard lock(g.mutex);
      Refill(g, tc, c);
    }
    if (Node* blk = tc.free[c]) [[likely]] {
      tc.free[c] = blk->next;
      --tc.count[c];
      return blk;
    }
  }
  return nullptr;
}

[[gnu::always_inline]] inline bool SmallDelete(void* p) {
  uint8_t* const b = g_begin.load(std::memory_order_relaxed);
  uint8_t* const q = static_cast<uint8_t*>(p);
  if (!b || q < b || q >= g_end.load(std::memory_order_relaxed)) return false;
  const uint32_t c = g_piece_class[size_t(q - b) / kPiece];
  Cache& tc = t_cache;
  Node* n = static_cast<Node*>(p);
  n->next = tc.free[c];
  tc.free[c] = n;
  if (++tc.count[c] > kBatch[c]) [[unlikely]] Release(tc, c, kBatch[c] / 2);
  return true;
}

void* SystemNew(size_t n) {
  for (;;) {
    if (void* p = std::malloc(n ? n : 1)) return p;
    std::new_handler h = std::get_new_handler();
    if (!h) throw std::bad_alloc();
    h();
  }
}

}  // namespace

namespace nfscarbon::small_alloc {

void Enable() {
  const int mb = REXCVAR_GET(nfscarbon_small_alloc_mb);
  if (mb <= 0 || g_begin.load(std::memory_order_acquire)) return;
  const size_t bytes = std::min(size_t(mb) << 20, kMaxArena);
  // On a 2 MB boundary, so that the whole arena takes few TLB entries where the kernel maps the heap in 2 MB blocks.
  void* arena = nullptr;
  if (posix_memalign(&arena, size_t(2) << 20, bytes) != 0) arena = nullptr;
  if (!arena) {
    REXLOG_WARN("[alloc] nfscarbon_small_alloc_mb: {} MB not available; the system allocator stays", mb);
    return;
  }
  {
    Global& g = G();
    std::lock_guard lock(g.mutex);
    g.carve = static_cast<uint8_t*>(arena);
    g.large_end = static_cast<uint8_t*>(arena) + bytes / 8 * 5;
  }
  g_end.store(static_cast<uint8_t*>(arena) + bytes, std::memory_order_release);
  g_begin.store(static_cast<uint8_t*>(arena), std::memory_order_release);
  REXLOG_INFO("[alloc] small C++ allocations (up to {} bytes) from a {} MB arena, free lists of each thread "
              "(nfscarbon_small_alloc_mb)", kMaxSmall, bytes >> 20);
}

}  // namespace nfscarbon::small_alloc

void* operator new(std::size_t n) {
  if (void* p = SmallNew(n)) return p;
  return SystemNew(n);
}
void* operator new[](std::size_t n) {
  if (void* p = SmallNew(n)) return p;
  return SystemNew(n);
}
void* operator new(std::size_t n, const std::nothrow_t&) noexcept {
  if (void* p = SmallNew(n)) return p;
  return std::malloc(n ? n : 1);
}
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept {
  if (void* p = SmallNew(n)) return p;
  return std::malloc(n ? n : 1);
}
void operator delete(void* p) noexcept {
  if (p && !SmallDelete(p)) std::free(p);
}
void operator delete[](void* p) noexcept {
  if (p && !SmallDelete(p)) std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
  if (p && !SmallDelete(p)) std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept {
  if (p && !SmallDelete(p)) std::free(p);
}
void operator delete(void* p, const std::nothrow_t&) noexcept {
  if (p && !SmallDelete(p)) std::free(p);
}
void operator delete[](void* p, const std::nothrow_t&) noexcept {
  if (p && !SmallDelete(p)) std::free(p);
}

#else

namespace nfscarbon::small_alloc {
void Enable() {}
}  // namespace nfscarbon::small_alloc

#endif
