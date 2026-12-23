// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx (2026-12-23): a guest range that has held the same bytes for a while, checked a quarter at a time.
//
// The renderer keeps copies of the game's vertices, indices and linear textures and must notice when the game writes
// the originals. This port's guest code marks no written pages (no store cards), so every copy's range was hashed whole
// at its first use after every kick: at a crowded race start ~1,300 checks and 6 MB of guest memory a frame, for a few
// changes a second. A tenth of the render thread, and three times the size of the cache the four cores share.
//
// A range found the same in kSettledFrames frames in a row is settled: from then on each frame reads every fourth cache
// line of it, another quarter each frame, and compares that quarter's hash with the one taken when it settled; a second
// look in the same frame asks nothing. Any difference sends it back to the whole hash (which the caller then sees fail).
// What this can miss: a write that does not cover four lines in a row (under 320 bytes) into a range that had been still
// can be seen up to three frames late; a longer one (a mesh loaded over another, a deformed body, a buffer filled
// again) is seen at once.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace renut::gpu::settled {

constexpr uint32_t kParts = 4;
constexpr uint8_t kSettledFrames = 30;
constexpr size_t kLeastBytes = 512;  // a smaller range: the whole hash (a handful of lines)

// The hash of the cache lines of [data, data + size) whose number (by address) is 'part' modulo kParts. 'Hash' is
// (const void *, size_t, uint64_t seed) -> uint64_t.
template <class Hash>
uint64_t PartHash(const uint8_t *data, size_t size, uint32_t part, uint64_t seed, Hash &&hash) {
  constexpr uintptr_t kLine = 64;
  alignas(64) uint8_t gathered[1024];
  size_t at = 0;
  uint64_t h = seed;
  const uintptr_t begin = reinterpret_cast<uintptr_t>(data), end = begin + size;
  uintptr_t line = (begin & ~(kLine - 1)) + ((part - uint32_t(begin / kLine)) % kParts) * kLine;
  for (; line < end; line += kParts * kLine) {
    __builtin_prefetch(reinterpret_cast<const void *>(line + 4 * kParts * kLine));
    if (line >= begin && line + kLine <= end) [[likely]] {
      std::memcpy(gathered + at, reinterpret_cast<const void *>(line), kLine);
      at += kLine;
    } else {
      const uintptr_t from = std::max(line, begin), to = std::min(line + kLine, end);
      std::memcpy(gathered + at, reinterpret_cast<const void *>(from), to - from);
      at += to - from;
    }
    if (at > sizeof(gathered) - kLine) {
      h = hash(gathered, at, h);
      at = 0;
    }
  }
  return at ? hash(gathered, at, h) : h;
}

// What a copy keeps of its range's checks.
struct Range {
  uint64_t part[kParts] = {};
  uint64_t frame = UINT64_MAX;  // the frame it was last looked at
  uint8_t still = 0;            // frames in a row found the same (kSettledFrames: settled)

  bool Settled() const { return still >= kSettledFrames; }
  void Forget() { still = 0; }
  // A settled range's look in 'now': true when nothing changed that it can see. 'parts(p)' hashes part p.
  template <class Parts>
  bool Same(uint64_t now, uint32_t stagger, Parts &&parts) {
    if (frame == now)
      return true;
    const uint32_t p = uint32_t(now + stagger) % kParts;
    if (parts(p) != part[p])
      return false;
    frame = now;
    return true;
  }
  // The whole hash found the range the same (or not) in 'now'.
  template <class Parts>
  void Note(bool same, uint64_t now, Parts &&parts) {
    if (!same) {
      still = 0;
      return;
    }
    if (frame == now || Settled())
      return;
    frame = now;
    if (++still == kSettledFrames)
      for (uint32_t p = 0; p < kParts; ++p)
        part[p] = parts(p);
  }
};

}  // namespace renut::gpu::settled
