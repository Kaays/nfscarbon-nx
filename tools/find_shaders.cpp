// Takes every shader container out of the player's own game files: the first step of making the game's shaders without
// playing for them (docs/deko3d-port.md, "Every shader from the game's files"; tools/deko3d_game_shaders.sh runs it).
//
//   find_shaders <output folder> [--known <folder>] <game_root and/or guest image> ...
//
// A container is what Direct3D's CreateVertexShader / CreatePixelShader get: flags 0x102A11xx (bit 0: a vertex shader),
// the size of its virtual part, the size of its microcode, and offsets into the first. Carbon's are searched for in the
// bytes of every file, in the blocks packed with JDLZ inside them, and in default.xex's image as it is in memory
// (assets/guest_image_<region>.bin, written by tools/codegen.sh: the .xex itself is packed). Each one goes to
// <output>/{vs,ps}_<xxh3>.bin, the name the console's captures have and the hash the renderer looks up.
// --known: a folder of shaders known to be used, by name ({vs,ps}_<hash>.bin or .glsl: the console's captures, or what the
// last translation made); says which of them were not found, and ends with 3 when some were not.
//
// Nothing is changed in the game's files. The output is game data: never commit or distribute it.
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

#define XXH_INLINE_ALL
#include "../app/thirdparty/reblue-XenosRecomp/thirdparty/xxHash/xxhash.h"

namespace fs = std::filesystem;

static uint32_t BE(const uint8_t *p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
static uint32_t LE(const uint8_t *p) { return uint32_t(p[3]) << 24 | uint32_t(p[2]) << 16 | uint32_t(p[1]) << 8 | p[0]; }

struct Found {
  std::map<std::string, std::string> shaders;  // name -> where it was first seen
  std::set<uint32_t> other_flags;              // containers of another version (none expected)
  size_t copies = 0;
};

// The checks are what the console's captured containers all keep: every offset inside the virtual part, microcode there.
static bool IsContainer(const uint8_t *p, size_t left) {
  if (left < 36) return false;
  const uint32_t virt = BE(p + 4), phys = BE(p + 8), zero = BE(p + 12), constants = BE(p + 16), defs = BE(p + 20),
                 shader = BE(p + 24);
  return virt >= 36 && virt <= 0x10000 && !(virt & 3) && phys >= 12 && phys <= 0x10000 && !(phys & 3) && zero == 0 &&
         uint64_t(virt) + phys <= left && constants < virt && defs < virt && shader >= 36 && shader < virt &&
         BE(p + 28) == 0 && BE(p + 32) == 0;
}

static void Scan(const uint8_t *data, size_t size, const std::string &where, const fs::path &out, Found &found) {
  const uint8_t *p = data, *end = data + size;
  while (size_t(end - p) >= 36 && (p = static_cast<const uint8_t *>(std::memchr(p, 0x10, size_t(end - p) - 35)))) {
    if (p[1] != 0x2A || p[2] < 0x0E || p[2] > 0x12 || !IsContainer(p, size_t(end - p))) {
      ++p;
      continue;
    }
    if (p[2] != 0x11) {
      found.other_flags.insert(BE(p));
      ++p;
      continue;
    }
    const size_t length = size_t(BE(p + 4)) + BE(p + 8);
    char name[32];
    std::snprintf(name, sizeof(name), "%cs_%016llx.bin", p[3] & 1 ? 'v' : 'p',
                  static_cast<unsigned long long>(XXH3_64bits(p, length)));
    if (found.shaders.emplace(name, where + " +" + std::to_string(p - data)).second) {
      std::ofstream f(out / name, std::ios::binary);
      if (!f.write(reinterpret_cast<const char *>(p), std::streamsize(length))) {
        std::fprintf(stderr, "cannot write %s\n", (out / name).string().c_str());
        std::exit(1);
      }
    } else {
      ++found.copies;
    }
    p += length;
  }
}

// JDLZ, the LZ77 of EA Black Box's games: two flag bytes at a time, one bit a literal or a match, one bit the match's
// form (short distance and long length, or the reverse). False for a block that is not sound.
static bool UnpackJdlz(const uint8_t *in, size_t in_size, std::vector<uint8_t> &out, size_t out_size) {
  out.clear();
  out.reserve(out_size);
  size_t at = 16;
  uint32_t kinds = 1, forms = 1;
  while (at < in_size && out.size() < out_size) {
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
      if (distance > out.size()) return false;
      for (; length && out.size() < out_size; --length) out.push_back(out[out.size() - distance]);
    } else {
      if (at >= in_size) return false;
      out.push_back(in[at++]);
    }
    kinds >>= 1;
  }
  return out.size() == out_size;
}

struct Packed {
  size_t blocks = 0, bad = 0, other = 0;
  uint64_t bytes = 0;
};

static void ScanPacked(const std::vector<uint8_t> &data, const std::string &where, const fs::path &out, Found &found,
                       Packed &packed) {
  const uint8_t *begin = data.data(), *p = begin, *end = begin + data.size();
  std::vector<uint8_t> raw;
  while (end - p >= 16 && (p = static_cast<const uint8_t *>(memmem(p, size_t(end - p), "JDLZ", 4))) && end - p >= 16) {
    // "JDLZ", version 2, header size 16, flags; the unpacked and packed sizes (little endian; big endian tried too).
    bool ok = false;
    if (p[4] == 2 && p[5] == 0x10) {
      for (int order = 0; order < 2 && !ok; ++order) {
        const uint32_t unpacked = order ? BE(p + 8) : LE(p + 8), size = order ? BE(p + 12) : LE(p + 12);
        if (size < 17 || size > size_t(end - p) || unpacked == 0 || unpacked > (64u << 20)) continue;
        if (!UnpackJdlz(p, size, raw, unpacked)) continue;
        ok = true;
        ++packed.blocks;
        packed.bytes += unpacked;
        Scan(raw.data(), raw.size(), where + " +" + std::to_string(p - begin) + " (JDLZ)", out, found);
        p += size;
      }
      if (!ok) ++packed.bad;
    }
    if (!ok) p += 4;
  }
  // Other packers of the same family: only counted, so the report says when there is something this tool cannot open.
  for (const char *magic : {"HUFF", "COMP", "RAWW"}) {
    for (p = begin; end - p >= 16 && (p = static_cast<const uint8_t *>(memmem(p, size_t(end - p), magic, 4))); p += 4)
      if (end - p >= 16 && p[4] >= 1 && p[4] <= 2 && p[5] == 0x10) ++packed.other;
  }
}

int main(int argc, char **argv) {
  std::vector<std::string> inputs;
  std::string out_name, known;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--known") && i + 1 < argc) known = argv[++i];
    else if (out_name.empty()) out_name = argv[i];
    else inputs.push_back(argv[i]);
  }
  if (inputs.empty()) {
    std::fprintf(stderr, "find_shaders <output folder> [--known <folder>] <game_root and/or guest image> ...\n");
    return 1;
  }
  const fs::path out(out_name);
  if (fs::exists(out) && !fs::is_empty(out)) {
    std::fprintf(stderr, "%s is not empty\n", out_name.c_str());
    return 1;
  }
  fs::create_directories(out);

  std::vector<fs::path> files;
  for (const std::string &input : inputs) {
    if (fs::is_directory(input)) {
      for (const auto &e : fs::recursive_directory_iterator(input))
        if (e.is_regular_file()) files.push_back(e.path());
    } else if (fs::is_regular_file(input)) {
      files.push_back(input);
    } else {
      std::fprintf(stderr, "%s: no such file or folder\n", input.c_str());
      return 1;
    }
  }
  std::sort(files.begin(), files.end());

  Found found;
  Packed packed;
  uint64_t bytes = 0;
  constexpr size_t kPart = size_t(512) << 20, kOverlap = size_t(16) << 20;  // big files in parts, never cut at a block
  for (const fs::path &path : files) {
    const uint64_t size = fs::file_size(path);
    std::ifstream f(path, std::ios::binary);
    const size_t shaders_before = found.shaders.size(), copies_before = found.copies, blocks_before = packed.blocks;
    for (uint64_t at = 0; at < size;) {
      std::vector<uint8_t> data(size_t(std::min<uint64_t>(size - at, kPart + kOverlap)));
      f.seekg(std::streamoff(at));
      if (!f.read(reinterpret_cast<char *>(data.data()), std::streamsize(data.size()))) {
        std::fprintf(stderr, "cannot read %s\n", path.string().c_str());
        return 1;
      }
      const std::string where = path.filename().string() + (at ? " part at " + std::to_string(at) : "");
      Scan(data.data(), data.size(), where, out, found);
      ScanPacked(data, where, out, found, packed);
      if (size - at <= kPart + kOverlap) break;
      at += kPart;
    }
    bytes += size;
    if (found.shaders.size() != shaders_before || found.copies != copies_before)
      std::printf("%-28s %4zu new shaders, %zu more copies (%zu JDLZ blocks)\n", path.filename().string().c_str(),
                  found.shaders.size() - shaders_before, found.copies - copies_before, packed.blocks - blocks_before);
    std::fflush(stdout);
  }

  size_t vertex = 0;
  std::ofstream list(out / "where.txt");
  for (const auto &[name, where] : found.shaders) {
    vertex += name[0] == 'v';
    list << name << '\t' << where << '\n';
  }
  std::printf("Searched %zu files, %.1f MB, and %zu JDLZ blocks (%.1f MB unpacked, %zu not sound).\n", files.size(),
              double(bytes) / 1048576.0, packed.blocks, double(packed.bytes) / 1048576.0, packed.bad);
  if (packed.other) std::printf("Blocks of other packers (HUFF, COMP, RAWW), not opened: %zu\n", packed.other);
  for (const uint32_t flags : found.other_flags) std::printf("Containers of another version, left out: %08X\n", flags);
  std::printf("Shaders: %zu (%zu vertex, %zu pixel)\n", found.shaders.size(), vertex, found.shaders.size() - vertex);

  size_t missing = 0;
  if (!known.empty()) {
    size_t total = 0;
    std::string names;
    for (const auto &e : fs::directory_iterator(known)) {
      std::string name = e.path().stem().string();
      const std::string kind = e.path().extension().string();
      std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(std::tolower(c)); });
      if ((kind != ".bin" && kind != ".glsl") || name.size() != 19 || name[2] != '_') continue;
      ++total;
      if (found.shaders.count(name + ".bin")) continue;
      ++missing;
      names += "  not found in the files: " + name + "\n";
    }
    std::printf("Of the %zu shaders known so far, %zu are among them.\n%s", total, total - missing, names.c_str());
  }
  return found.shaders.empty() ? 2 : missing ? 3 : 0;
}
