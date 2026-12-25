// The installer page's own module (wasm/game_shaders.*), from the player's disc to the text DXC compiles:
//   1. the executable's LZX data unpacked (libmspack);
//   2. the shader containers in the game's files (tools/shader_containers.h, the search tools/find_shaders.cpp does on the PC);
//   3. each one from Xbox 360 microcode to HLSL (XenosRecomp, app/thirdparty/reblue-XenosRecomp, with the options of
//      tools/xenos_recomp/CMakeLists.txt), and the numbers of the program's shader table.
// The numbers' text form is that of nfsmw-nx-installer's wasm/src/renut_hlsl_frontend.cpp (ChanseyIsTheBest's
// renut_nx_ultimate_installer, GPL-3.0), which lib/glsl_package.js reads. build_wasm.sh builds it.
#include <emscripten/emscripten.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "shader_recompiler.h"
#include "shader_containers.h"

extern "C" {
#include <mspack.h>
#include <lzx.h>
}

namespace {

std::map<std::string, std::vector<uint8_t>> g_found;  // <vs|ps>_<XXH3, 16 upper-case digits>
containers::Packed g_packed;
std::string g_text, g_numbers, g_error;

void Keep(const uint8_t *p, size_t length, bool vertex) {
  const std::string name = fmt::format("{}_{:016X}", vertex ? "vs" : "ps", uint64_t(XXH3_64bits(p, length)));
  g_found.try_emplace(name, p, p + length);
}

void ScanAll(const uint8_t *data, size_t size, size_t starts) {
  containers::Scan(data, size, starts, Keep, [](uint32_t) {});
}

// libmspack reads and writes through this "system": here both ends are memory.
struct MemoryFile {
  uint8_t *data;
  size_t size, at;
};
mspack_file *Open(mspack_system *, const char *, int) { return nullptr; }
void Close(mspack_file *) {}
int Read(mspack_file *f, void *to, int bytes) {
  auto *m = reinterpret_cast<MemoryFile *>(f);
  const size_t n = std::min(size_t(bytes), m->size - m->at);
  std::memcpy(to, m->data + m->at, n);
  m->at += n;
  return int(n);
}
int Write(mspack_file *f, void *from, int bytes) {
  auto *m = reinterpret_cast<MemoryFile *>(f);
  if (size_t(bytes) > m->size - m->at) return -1;
  std::memcpy(m->data + m->at, from, size_t(bytes));
  m->at += size_t(bytes);
  return bytes;
}
int Seek(mspack_file *, off_t, int) { return -1; }
off_t Tell(mspack_file *f) { return off_t(reinterpret_cast<MemoryFile *>(f)->at); }
void Message(mspack_file *, const char *, ...) {}
void *Alloc(mspack_system *, size_t bytes) { return std::calloc(1, bytes); }
void Free(void *p) { std::free(p); }
void Copy(void *from, void *to, size_t bytes) { std::memcpy(to, from, bytes); }

}  // namespace

extern "C" {

// The executable's image: 0 when exactly out_size bytes came out.
EMSCRIPTEN_KEEPALIVE int gs_unpack_lzx(uint8_t *in, size_t in_size, int window_bits, uint8_t *out, size_t out_size) {
  mspack_system system{Open, Close, Read, Write, Seek, Tell, Message, Alloc, Free, Copy, nullptr};
  MemoryFile from{in, in_size, 0}, to{out, out_size, 0};
  lzxd_stream *stream = lzxd_init(&system, reinterpret_cast<mspack_file *>(&from), reinterpret_cast<mspack_file *>(&to),
                                  window_bits, 0, 0x8000, off_t(out_size), 0);
  if (!stream) return -1;
  const int error = lzxd_decompress(stream, off_t(out_size));
  lzxd_free(stream);
  return error ? error : to.at == out_size ? 0 : -2;
}

EMSCRIPTEN_KEEPALIVE void gs_clear() {
  g_found.clear();
  g_packed = {};
}

// Looks for containers, in the bytes and in the JDLZ blocks, that start in the first `starts` bytes (the rest is there so that
// one which goes on past them is whole). Returns how many different ones there are so far.
EMSCRIPTEN_KEEPALIVE int gs_scan(const uint8_t *data, size_t size, size_t starts) {
  ScanAll(data, size, starts);
  containers::ForEachJdlz(data, size, starts, g_packed,
                          [](const uint8_t *raw, size_t raw_size, size_t) { ScanAll(raw, raw_size, raw_size); });
  return int(g_found.size());
}
EMSCRIPTEN_KEEPALIVE int gs_blocks() { return int(g_packed.blocks); }

EMSCRIPTEN_KEEPALIVE const char *gs_name(int index) {
  if (index < 0 || size_t(index) >= g_found.size()) return nullptr;
  return std::next(g_found.begin(), index)->first.c_str();
}

// 0: gs_hlsl() and gs_numbers() hold the shader's; otherwise gs_error() says why not.
EMSCRIPTEN_KEEPALIVE int gs_translate(int index, const char *common, size_t common_size) try {
  g_text.clear();
  g_numbers.clear();
  g_error.clear();
  auto &[name, bytes] = *std::next(g_found.begin(), index);
  // As tools/xenos_recomp's main.cpp: every vertex shader writes the user clip plane's distance.
  static ShaderRecompiler recompiler;
  recompiler = {};
  recompiler.userClipPlane = true;
  recompiler.recompile(bytes.data(), std::string_view(common, common_size));
  if (recompiler.out.empty() || recompiler.isPixelShader != (name[0] == 'p')) throw std::runtime_error("nothing came out");
  g_text = recompiler.out;
  g_numbers = fmt::format("hash 0x{}\nspecConstantsMask {}\nvertexFetchMemoryMask {}\ntextureFetchMask {}\nshaderFlags {}\n"
                          "memExportConstants",
                          name.substr(3), recompiler.specConstantsMask, recompiler.vertexFetchMemoryMask,
                          recompiler.textureFetchMask, recompiler.shaderFlags);
  for (uint32_t m : recompiler.memExportConstants) g_numbers += fmt::format(" {}", m);
  g_numbers += "\nfloatConstants";
  for (uint32_t m : recompiler.floatConstants) g_numbers += fmt::format(" {}", m);
  g_numbers += "\n";
  for (const auto &i : recompiler.vertexInputs)
    g_numbers += fmt::format("vertexInput {} {} {} {} {} {} {}\n", i.usage, i.usageIndex, i.fetchIndex, i.format, i.flags,
                             i.strideDwords, i.offsetDwords);
  for (const auto &l : recompiler.cbufLiterals)
    g_numbers += fmt::format("literal {} {} {} {} {}\n", l[0], l[1], l[2], l[3], l[4]);
  return 0;
} catch (const std::exception &e) {
  g_error = e.what();
  return 1;
}
EMSCRIPTEN_KEEPALIVE const char *gs_hlsl() { return g_text.c_str(); }
EMSCRIPTEN_KEEPALIVE const char *gs_numbers() { return g_numbers.c_str(); }
EMSCRIPTEN_KEEPALIVE const char *gs_error() { return g_error.c_str(); }

}  // extern "C"
