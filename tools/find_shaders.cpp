// Takes every shader container out of the player's own game files: the first step of making the game's shaders without
// playing for them (docs/deko3d-port.md, "Every shader from the game's files"; tools/deko3d_game_shaders.sh runs it).
//
//   find_shaders <output folder> [--known <folder>] <game_root and/or guest image> ...
//
// The containers (tools/shader_containers.h, which the installer page uses too) are searched for in the bytes of every
// file, in the blocks packed with JDLZ inside them, and in default.xex's image as it is in memory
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
#include "shader_containers.h"

namespace fs = std::filesystem;

struct Found {
  std::map<std::string, std::string> shaders;  // name -> where it was first seen
  std::set<uint32_t> other_flags;              // containers of another version (none expected)
  size_t copies = 0;
};

static void Scan(const uint8_t *data, size_t size, const std::string &where, const fs::path &out, Found &found) {
  containers::Scan(
      data, size, size,
      [&](const uint8_t *p, size_t length, bool vertex) {
        char name[32];
        std::snprintf(name, sizeof(name), "%cs_%016llx.bin", vertex ? 'v' : 'p',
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
      },
      [&](uint32_t flags) { found.other_flags.insert(flags); });
}

static void ScanPacked(const std::vector<uint8_t> &data, const std::string &where, const fs::path &out, Found &found,
                       containers::Packed &packed, size_t &other_packers) {
  containers::ForEachJdlz(data.data(), data.size(), data.size(), packed, [&](const uint8_t *raw, size_t size, size_t at) {
    Scan(raw, size, where + " +" + std::to_string(at) + " (JDLZ)", out, found);
  });
  // Other packers of the same family: only counted, so the report says when there is something this tool cannot open.
  const uint8_t *begin = data.data(), *p = begin, *end = begin + data.size();
  for (const char *magic : {"HUFF", "COMP", "RAWW"}) {
    for (p = begin; end - p >= 16 && (p = static_cast<const uint8_t *>(memmem(p, size_t(end - p), magic, 4))); p += 4)
      if (end - p >= 16 && p[4] >= 1 && p[4] <= 2 && p[5] == 0x10) ++other_packers;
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
  containers::Packed packed;
  size_t other_packers = 0;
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
      ScanPacked(data, where, out, found, packed, other_packers);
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
  if (other_packers) std::printf("Blocks of other packers (HUFF, COMP, RAWW), not opened: %zu\n", other_packers);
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
