// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: runs args_in_registers.cpp (from nfsmw-nx's code generator, BSD-3-Clause) over the code a codegen has
// written, in place. There it is an option of the generator; here a step of its own, because the functions that keep the
// old calling convention are the hooked ones, and an edition's hook addresses are known only after its codegen
// (tools/map_edition.py, tools/region_sources.py).
//
//   args_in_registers <generated folder> <file with the hooked functions, one name a line> [--poison]
//
// tools/codegen.sh builds and runs it.
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "args_in_registers.h"

namespace fs = std::filesystem;

static std::string Read(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::stringstream text;
  text << in.rdbuf();
  return text.str();
}

static bool Write(const fs::path& path, const std::string& text) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << text;
  return bool(out.flush());
}

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: args_in_registers <generated folder> <hooked functions file> [--poison]\n");
    return 2;
  }
  const fs::path folder = argv[1];
  rex::codegen::ArgsInRegistersOptions options;
  options.poison = argc > 3 && std::string(argv[3]) == "--poison";
  std::ifstream list(argv[2]);
  if (!list) {
    std::fprintf(stderr, "cannot read %s\n", argv[2]);
    return 1;
  }
  for (std::string line; std::getline(list, line);)
    if (!line.empty())
      options.excluded.insert(line);

  struct Source {
    fs::path path, header;
    std::string head;       // before the first function
    size_t first = 0, count = 0;
  };
  std::vector<Source> sources;
  std::vector<std::string> names, bodies;
  static const std::string kDefine = "\nDEFINE_REX_FUNC(";
  std::vector<fs::path> files;
  for (const auto& entry : fs::directory_iterator(folder)) {
    const std::string name = entry.path().filename().string();
    if (name.find("_recomp.") != std::string::npos && entry.path().extension() == ".cpp")
      files.push_back(entry.path());
  }
  std::sort(files.begin(), files.end());
  for (const fs::path& path : files) {
    const std::string text = Read(path);
    if (text.find("__fast_") != std::string::npos) {
      std::fprintf(stderr, "%s has been through this step already\n", path.string().c_str());
      return 1;
    }
    Source source;
    source.path = path;
    std::string header = path.filename().string();
    header.replace(header.find("_recomp."), 8, "_funcs.");
    source.header = folder / fs::path(header).replace_extension(".h");
    source.first = bodies.size();
    size_t at = text.find(kDefine);
    source.head = text.substr(0, at == std::string::npos ? text.size() : at + 1);
    while (at != std::string::npos) {
      const size_t begin = at + 1, next = text.find(kDefine, begin);
      const size_t name = begin + kDefine.size() - 1;
      names.push_back(text.substr(name, text.find(')', name) - name));
      bodies.push_back(text.substr(begin, next == std::string::npos ? std::string::npos : next + 1 - begin));
      at = next;
    }
    source.count = bodies.size() - source.first;
    sources.push_back(std::move(source));
  }
  if (bodies.empty()) {
    std::fprintf(stderr, "no generated functions in %s\n", argv[1]);
    return 1;
  }

  std::vector<std::vector<std::string>> declarations;
  rex::codegen::ArgsInRegistersStats stats;
  try {
    rex::codegen::ApplyArgsInRegisters(names, bodies, declarations, options, &stats);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
  }
  for (const Source& source : sources) {
    std::string text = source.head;
    std::set<std::string> prototypes;
    for (size_t i = source.first; i < source.first + source.count; ++i) {
      text += bodies[i];
      prototypes.insert(declarations[i].begin(), declarations[i].end());
    }
    std::string header = Read(source.header);
    if (header.empty()) {
      std::fprintf(stderr, "cannot read %s\n", source.header.string().c_str());
      return 1;
    }
    if (options.poison)
      header += "#ifndef ME_ARGS_POISON\n#define ME_ARGS_POISON(mask) ((void)0)\n#endif\n";
    for (const std::string& line : prototypes)
      header += line + "\n";
    if (!Write(source.path, text) || !Write(source.header, header)) {
      std::fprintf(stderr, "cannot write %s\n", source.path.string().c_str());
      return 1;
    }
  }
  std::printf("%zu functions, %zu converted (%zu of them called only indirectly), %zu direct calls with %zu arguments "
              "by value, %zu calls with the old convention\n",
              stats.functions, stats.eligible, stats.combined, stats.fastSites, stats.argsByValue, stats.unknownSites);
  return 0;
}
