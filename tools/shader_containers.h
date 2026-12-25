// The search for shader containers in the game's files, used on the PC (tools/find_shaders.cpp) and by the installer page
// (installer/wasm/src/game_shaders.cpp), so both find the same ones. A container is what Direct3D's CreateVertexShader /
// CreatePixelShader get: flags 0x102A11xx (bit 0: a vertex shader), the size of its virtual part, the size of its microcode,
// and offsets into the first.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace containers {

inline uint32_t BE(const uint8_t *p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
inline uint32_t LE(const uint8_t *p) { return uint32_t(p[3]) << 24 | uint32_t(p[2]) << 16 | uint32_t(p[1]) << 8 | p[0]; }

// The checks are what the console's captured containers all keep: every offset inside the virtual part, microcode there.
inline bool IsContainer(const uint8_t *p, size_t left) {
  if (left < 36) return false;
  const uint32_t virt = BE(p + 4), phys = BE(p + 8), zero = BE(p + 12), constants = BE(p + 16), defs = BE(p + 20),
                 shader = BE(p + 24);
  return virt >= 36 && virt <= 0x10000 && !(virt & 3) && phys >= 12 && phys <= 0x10000 && !(phys & 3) && zero == 0 &&
         uint64_t(virt) + phys <= left && constants < virt && defs < virt && shader >= 36 && shader < virt &&
         BE(p + 28) == 0 && BE(p + 32) == 0;
}

// found(p, length, vertex) for every container that starts in the first `starts` bytes; other(flags) for one of another version.
template <typename Found, typename Other>
void Scan(const uint8_t *data, size_t size, size_t starts, Found &&found, Other &&other) {
  const uint8_t *p = data, *end = data + size, *last = data + starts;
  while (p < last && size_t(end - p) >= 36 && (p = static_cast<const uint8_t *>(std::memchr(p, 0x10, size_t(end - p) - 35)))) {
    if (p >= last) return;
    if (p[1] != 0x2A || p[2] < 0x0E || p[2] > 0x12 || !IsContainer(p, size_t(end - p))) {
      ++p;
      continue;
    }
    if (p[2] != 0x11) {
      other(BE(p));
      ++p;
      continue;
    }
    const size_t length = size_t(BE(p + 4)) + BE(p + 8);
    found(p, length, (p[3] & 1) != 0);
    p += length;
  }
}

// JDLZ, the LZ77 of EA Black Box's games: two flag bytes at a time, one bit a literal or a match, one bit the match's
// form (short distance and long length, or the reverse). False for a block that is not sound.
inline bool UnpackJdlz(const uint8_t *in, size_t in_size, std::vector<uint8_t> &out, size_t out_size) {
  out.resize(out_size);
  uint8_t *const o = out.data();
  size_t at = 16, n = 0;
  uint32_t kinds = 1, forms = 1;
  while (at < in_size && n < out_size) {
    if (kinds == 1) kinds = in[at++] | 0x100u;
    if (forms == 1) {
      if (at >= in_size) return false;
      forms = in[at++] | 0x100u;
    }
    if (kinds & 1) {
      if (at + 1 >= in_size) return false;
      size_t distance, length;
      if (forms & 1) {
        length = (in[at + 1] | size_t(in[at] & 0xF0) << 4) + 3;
        distance = (in[at] & 0x0F) + 1;
      } else {
        distance = (in[at + 1] | size_t(in[at] & 0xE0) << 3) + 17;
        length = (in[at] & 0x1F) + 3;
      }
      at += 2;
      forms >>= 1;
      if (distance > n) return false;
      for (; length && n < out_size; --length, ++n) o[n] = o[n - distance];
    } else {
      if (at >= in_size) return false;
      o[n++] = in[at++];
    }
    kinds >>= 1;
  }
  return n == out_size;
}

struct Packed {
  size_t blocks = 0, bad = 0;
  uint64_t bytes = 0;
};

// unpacked(data, size, offset) for every JDLZ block that starts in the first `starts` bytes. The header: "JDLZ", version 2,
// header size 16, flags; the unpacked and packed sizes (little endian; big endian tried too).
template <typename Unpacked>
void ForEachJdlz(const uint8_t *data, size_t size, size_t starts, Packed &packed, Unpacked &&unpacked) {
  std::vector<uint8_t> raw;
  const uint8_t *p = data, *end = data + size, *last = data + starts;
  while (p < last && end - p >= 16 && (p = static_cast<const uint8_t *>(std::memchr(p, 'J', size_t(end - p) - 15)))) {
    if (p >= last) return;
    if (std::memcmp(p, "JDLZ", 4) != 0) {
      ++p;
      continue;
    }
    bool ok = false;
    if (p[4] == 2 && p[5] == 0x10) {
      for (int order = 0; order < 2 && !ok; ++order) {
        const uint32_t raw_size = order ? BE(p + 8) : LE(p + 8), in_size = order ? BE(p + 12) : LE(p + 12);
        if (in_size < 17 || in_size > size_t(end - p) || raw_size == 0 || raw_size > (64u << 20)) continue;
        if (!UnpackJdlz(p, in_size, raw, raw_size)) continue;
        ok = true;
        ++packed.blocks;
        packed.bytes += raw_size;
        unpacked(raw.data(), raw.size(), size_t(p - data));
        p += in_size;
      }
      if (!ok) ++packed.bad;
    }
    if (!ok) p += 4;
  }
}

}  // namespace containers
