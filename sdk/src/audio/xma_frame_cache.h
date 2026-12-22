// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: the cache of decoded XMA frames, from nfsmw-nx's sdk/src/audio/xma_context.cpp (StevensND, GPL-3.0;
// written there by banjo-nx and blur-nx, whose notes are kept below). Included by xma_context.cpp alone.
//
// Carbon's races ask for 25,000 to 45,000 frames in 10 s, most of them the same short engine and tyre loops again:
// about 0.36 of a core of FFmpeg on the console, in the stretches where the game's own threads need it.
//
// The codec's state after a frame depends on that frame's bits alone (FFmpeg's wmaprodec.c: decode_frame resets
// reuse_sf for every channel; the carry is out[spf .. 1.5 spf) of that frame's own IMDCT, which its subframes tile,
// while wmapro_window mixes only a frame's first subframe with the carry, inside [0, spf); xmaframes_decode_packet
// starts a fresh bit buffer every frame; untouched channels are zeroed; a channel's first subframe reads every scale
// factor band fresh). So the samples of a frame depend on (the format, the previous frame, the frame), and decoding the
// last answered frame puts the codec where decoding the whole run would. The key is that triple, the previous packet
// none after an open (a fresh codec); a node holds both packets' bytes, compared in full, and the samples. Full, the
// cache evicts (a clock over the nodes). audio_xma_cache_verify decodes every frame anyway and compares.
//
// Checked for this port (2026-12-22) with the same FFmpeg on a PC, generated frames it decodes without an error, chains
// of 40 against (previous, frame) alone: 24,821 compared, 0 different. One exception, 721 of 779: a frame whose first
// subframe sends no coefficients and whose next one sends no scale factors either. FFmpeg then uses the scale factors
// left from older frames (decode_scale_factors, reuse_sf 0 and cur_subframe not 0), so the stream itself does not say
// what that frame sounds like. The one answer in 128 compared at run time counts it if a game's sound has any.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging.h>

#if defined(__ARM_FEATURE_CRC32)
#include <arm_acle.h>
#endif

REXCVAR_DECLARE(int32_t, audio_xma_cache_mb);

namespace rex::audio {
namespace {

struct FrameNode {
  uint64_t key = 0;        // its slot's key in the table (EraseKey)
  uint64_t format = 0;     // FormatKey
  uint32_t prev_size = 0;  // the previous packet's bytes (0: none, a fresh codec)
  uint32_t packet_size = 0;
  uint32_t pcm_bytes = 0;
  uint32_t cost = 0;       // its share of FrameCache::bytes; 0: a free node
  uint8_t referenced = 0;  // the clock's mark: answered since the hand last passed it
  std::unique_ptr<uint8_t[]> data;  // the previous packet, the packet, the samples
  const uint8_t* prev() const { return data.get(); }
  const uint8_t* packet() const { return data.get() + prev_size; }
  const uint8_t* pcm() const { return data.get() + prev_size + packet_size; }
};

struct FrameCache {
  std::mutex mutex;
  std::deque<FrameNode> nodes;  // (a deque: no 100,000-node moves when it grows)
  std::vector<uint32_t> free_nodes;
  size_t hand = 0;  // the clock's (EvictOne)
  // blur-nx (2026-11-13, M-04 of docs/cpu-moonshots-50-1113.md, the audit's rework): the key table as open addressing
  // (a power-of-two array of (key, node index + 1) slots, linear probing, at most half full), where an unordered_map of
  // vectors took a divide for the bucket and three dependent loads before the node. FindNode compares the format, the
  // sizes and both packets' bytes: the key only finds the candidates.
  struct KeySlot {
    uint64_t key = 0;
    uint32_t index_plus1 = 0;  // 0: empty
  };
  std::vector<KeySlot> table = std::vector<KeySlot>(size_t(1) << 16);
  size_t table_used = 0;
  size_t bytes = 0;
  size_t live = 0;  // nodes
  // The 10 s counts (the XMA decoder's report).
  uint64_t answered = 0, decoded = 0, caught_up = 0, unkeyed = 0, verified = 0, differ = 0, evicted = 0;
  // blur-nx (2026-11-13, M-05 lazy open): new sounds (under the lock), and codecs really opened (OpenCodec, which runs
  // outside it)
  uint64_t fresh = 0;
  std::atomic<uint64_t> opens{0};
  std::atomic<uint64_t> resets{0};  // codecs put back to the state of a fresh one instead (xma_context.cpp)
  uint64_t collisions = 0;  // key, format and sizes equal, bytes not
};
FrameCache& Cache() {
  static FrameCache c;
  return c;
}

uint64_t FormatKey(int sample_rate, bool stereo) { return uint64_t(uint32_t(sample_rate)) << 1 | uint64_t(stereo); }

// A packet's hash, from a seed (the format): for the key only (FindNode compares the bytes).
// banjo-nx (2026-10-27, ARM pass): the A57's CRC32C instructions, 8 bytes each in two independent streams (the
// instruction's latency is 3 cycles; two chains keep it busy), where a multiply-xor a word was a 5-cycle chain: a
// 1-2 KB packet hashed at about a third of the cost. Other targets: the multiply-xor form.
uint64_t PacketKey(uint64_t seed, const uint8_t* data, size_t size) {
#if defined(__ARM_FEATURE_CRC32)
  uint32_t a = uint32_t(seed) ^ uint32_t(size), b = uint32_t(seed >> 32);
  size_t i = 0;
  for (; i + 16 <= size; i += 16) {
    uint64_t v0, v1;
    std::memcpy(&v0, data + i, 8);
    std::memcpy(&v1, data + i + 8, 8);
    a = __crc32cd(a, v0);
    b = __crc32cd(b, v1);
  }
  for (; i < size; ++i) a = __crc32cb(a, data[i]);
  return (uint64_t(b) << 32 | a) ^ seed * 0x9E3779B97F4A7C15ull;
#else
  uint64_t h = seed * 0x9E3779B97F4A7C15ull ^ size;
  size_t i = 0;
  for (; i + 8 <= size; i += 8) {
    uint64_t v;
    std::memcpy(&v, data + i, 8);
    h = (h ^ v) * 0xFF51AFD7ED558CCDull;
    h ^= h >> 29;
  }
  for (; i < size; ++i) h = (h ^ data[i]) * 0x100000001B3ull;
  return h ^ (h >> 32);
#endif
}

// The key of (previous packet, packet): the packet's hash with the previous one's mixed in (0: none, a fresh codec).
uint64_t PairKey(uint64_t prev_hash, uint64_t hash) {
  return hash ^ (prev_hash * 0xC2B2AE3D27D4EB4Full + 0x165667B19E3779F9ull);
}

// The key table's first slot for a key (the keys are CRC / multiply-xor mixes: their low bits are spread).
size_t SlotOf(const FrameCache& c, uint64_t key) { return size_t(key ^ (key >> 32)) & (c.table.size() - 1); }

// True when one more key would pass half the key table (InsertKey doubles it first).
bool KeysFull(const FrameCache& c) { return (c.table_used + 1) * 2 > c.table.size(); }

// The key table doubled. Port 421: std::bad_alloc from the new array leaves the table as it was (it is made before the
// swap); AddNode makes this room before it takes a node. Under the cache's lock.
void GrowKeys(FrameCache& c) {
  std::vector<FrameCache::KeySlot> old(c.table.size() * 2);
  old.swap(c.table);
  for (const FrameCache::KeySlot& s : old) {
    if (!s.index_plus1) continue;
    size_t i = SlotOf(c, s.key);
    while (c.table[i].index_plus1) i = (i + 1) & (c.table.size() - 1);
    c.table[i] = s;
  }
}

// One more (key, node) in the key table, doubled when it would pass half full. Under the cache's lock.
void InsertKey(FrameCache& c, uint64_t key, uint32_t index) {
  if (KeysFull(c)) GrowKeys(c);  // (from AddNode never: it has made the room already, port 421)
  size_t i = SlotOf(c, key);
  while (c.table[i].index_plus1) i = (i + 1) & (c.table.size() - 1);
  c.table[i].key = key;
  c.table[i].index_plus1 = index + 1;
  ++c.table_used;
}

// Node 'index' out of the key table (its key's slot run). Backward-shift deletion: each later slot of the run that
// may move back (its first slot is not cyclically in (hole, slot]) fills the hole, so every key stays reachable from
// its first slot without tombstones. Under the cache's lock.
void EraseKey(FrameCache& c, uint64_t key, uint32_t index) {
  const size_t mask = c.table.size() - 1;
  size_t i = SlotOf(c, key);
  for (;; i = (i + 1) & mask) {
    if (!c.table[i].index_plus1) return;  // (not in the table: cannot happen)
    if (c.table[i].index_plus1 == index + 1) break;
  }
  for (size_t j = i;;) {
    j = (j + 1) & mask;
    if (!c.table[j].index_plus1) break;
    const size_t home = SlotOf(c, c.table[j].key);
    const bool stays = i <= j ? (i < home && home <= j) : (i < home || home <= j);
    if (stays) continue;
    c.table[i] = c.table[j];
    i = j;
  }
  c.table[i] = FrameCache::KeySlot{};
  --c.table_used;
}

// The node of this (format, previous packet, packet), or null. Under the cache's lock.
FrameNode* FindNode(FrameCache& c, uint64_t key, uint64_t format, const uint8_t* prev, uint32_t prev_size,
                    const uint8_t* data, uint32_t size, uint32_t pcm_bytes) {
  for (size_t i = SlotOf(c, key); c.table[i].index_plus1; i = (i + 1) & (c.table.size() - 1)) {
    if (c.table[i].key != key) continue;
    FrameNode& n = c.nodes[c.table[i].index_plus1 - 1];
    if (n.format != format || n.prev_size != prev_size || n.packet_size != size || n.pcm_bytes != pcm_bytes) continue;
    if (std::memcmp(n.packet(), data, size) == 0 && std::memcmp(n.prev(), prev, prev_size) == 0) return &n;
    ++c.collisions;
  }
  return nullptr;
}

// blur-nx (2026-11-13, M-09): room for a node when the cache is full. The clock: from the hand, the first node not
// answered since the hand last passed it leaves (those passed lose their mark), so one turn at most clears every mark.
// A freed node is reused next, just behind the hand: a new node has a whole turn to be answered. False: no node left.
// Under the cache's lock.
bool EvictOne(FrameCache& c) {
  if (!c.live) return false;
  for (;;) {
    if (c.hand >= c.nodes.size()) c.hand = 0;
    const uint32_t index = uint32_t(c.hand++);
    FrameNode& n = c.nodes[index];
    if (!n.cost) continue;
    if (n.referenced) {
      n.referenced = 0;
      continue;
    }
    EraseKey(c, n.key, index);
    c.bytes -= n.cost;
    n.cost = 0;
    n.data.reset();
    c.free_nodes.push_back(index);  // (within the capacity AddNode reserved: no allocation, port 421)
    --c.live;
    ++c.evicted;
    return true;
  }
}

// Port 421: a refused allocation's line, at most 8 of them.
void NodeRefused(const FrameCache& c, size_t need, const char* what) {
  static std::atomic<uint32_t> refused{0};
  if (refused.fetch_add(1, std::memory_order_relaxed) < 8)
    REXAPU_WARN("XMA frame cache: the allocator refused {} ({} bytes of frame; {} nodes, {:.1f} MB cached): the frame "
                "is not cached",
                what, need, c.live, double(c.bytes) / double(1 << 20));
}

// A new node (room made first: EvictOne). Under the cache's lock.
// Port 421 (2026-11-30; Theft4-NX's XMA frame cache fail-soft, its U30 commit 37bf5bcc): the cache is optional, so an
// allocation refused here leaves the frame uncached (it was decoded; only its node is missing) instead of ending the
// game: Theft4's console run ended on std::bad_alloc from the node's new[] on the XMA worker. Everything a new node
// allocates is allocated before the cache changes: the node's bytes (new (std::nothrow)), a node at the end of the
// deque, room in free_nodes for every node (so EvictOne's push_back never allocates), the key table's doubling (so
// InsertKey's never does); a refusal takes the deque's new node back and returns with the cache as it was (the
// nodes evicted for the room stay evicted). No key: only the out-of-memory path changes, the rest is as before.
void AddNode(FrameCache& c, uint64_t key, uint64_t format, const uint8_t* prev, uint32_t prev_size, const uint8_t* data,
             uint32_t size, const uint8_t* pcm, uint32_t pcm_bytes) {
  const size_t need = size_t(prev_size) + size + pcm_bytes;
  const size_t cost = sizeof(FrameNode) + need;
  size_t limit = size_t(REXCVAR_GET(audio_xma_cache_mb)) << 20;
  if (cost > limit) return;
  while (c.bytes + cost > limit && EvictOne(c)) {
  }
  std::unique_ptr<uint8_t[]> bytes(new (std::nothrow) uint8_t[need]);  // port 421
  if (!bytes) [[unlikely]] {
    NodeRefused(c, need, "the node's bytes");
    return;
  }
  const bool append = c.free_nodes.empty();
  int step = 0;  // what is being allocated: 0 the deque's node, 1 room in free_nodes, 2 the key table's doubling
  try {
    if (append) {
      c.nodes.emplace_back();
      step = 1;
      if (c.free_nodes.capacity() < c.nodes.size())
        c.free_nodes.reserve(std::max(c.nodes.size(), c.free_nodes.capacity() * 2));
    }
    step = 2;
    if (KeysFull(c)) GrowKeys(c);
  } catch (const std::bad_alloc&) {
    if (append && step > 0) c.nodes.pop_back();  // (a default node, in no table and not in free_nodes)
    static constexpr const char* kWhat[] = {"a new node", "room in the free list", "the key table's doubling"};
    NodeRefused(c, need, kWhat[step]);
    return;
  }
  uint32_t index;
  if (!append) {
    index = c.free_nodes.back();
    c.free_nodes.pop_back();
  } else {
    index = uint32_t(c.nodes.size() - 1);
  }
  FrameNode& n = c.nodes[index];
  n.key = key;
  n.format = format;
  n.prev_size = prev_size;
  n.packet_size = size;
  n.pcm_bytes = pcm_bytes;
  n.cost = uint32_t(cost);
  n.referenced = 0;
  n.data = std::move(bytes);
  std::memcpy(n.data.get(), prev, prev_size);
  std::memcpy(n.data.get() + prev_size, data, size);
  std::memcpy(n.data.get() + prev_size + size, pcm, pcm_bytes);
  InsertKey(c, key, index);
  c.bytes += cost;
  ++c.live;
}

}  // namespace
}  // namespace rex::audio
