// Carbon native renderer: GLSL -> SPIR-V with glslang, plus an on-disk cache
// keyed by the hash of the GLSL source (so a translated shader is compiled
// once per install, not once per boot).
#pragma once

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace carbon::gpu {

class ShaderCompiler {
 public:
  ShaderCompiler();
  ~ShaderCompiler();

  void SetCacheDirectory(const std::filesystem::path& dir);
  // Read-only SPIR-V shipped with the release (shaders/spirv next to the NRO): looked up when the
  // cache directory does not have a key. Nothing is ever written there.
  void SetShippedDirectory(const std::filesystem::path& dir);
  // Cache key of a GLSL source (also the name of its SPIR-V file).
  static uint64_t KeyFor(const std::string& glsl);
  // Reads the SPIR-V cached under `key`, if any.
  bool LoadCached(uint64_t key, std::vector<uint32_t>& spirv);

  // Returns false and fills `error` if compilation fails.
  bool Compile(const std::string& glsl, bool vertex, std::vector<uint32_t>& spirv,
               std::string& error);

 private:
  std::mutex mutex_;
  std::filesystem::path cache_dir_;
  std::filesystem::path shipped_dir_;
};

}  // namespace carbon::gpu
