// Carbon native renderer: Vulkan backend core (frames, uploads, pipelines,
// draws, presentation).

#include "renderer.h"

#include <algorithm>
#if defined(__SWITCH__)
#include <malloc.h>
#endif
#include <cstddef>
#include <atomic>
#include <chrono>
#include <cmath>
#include <fstream>
#include <thread>
#include <type_traits>
#if defined(__ANDROID__)
#include <dlfcn.h>
#include <unistd.h>
#endif

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/system/gpu_plugin.h>
#include <rex/kernel/xboxkrnl/video.h>
#include <rex/system/xmemory.h>
#include <rex/system/xvideo.h>
#include <rex/ui/presenter.h>
#include <rex/ui/vulkan/device.h>
#include <rex/ui/vulkan/instance.h>
#include <rex/ui/vulkan/presenter.h>
#include <rex/ui/vulkan/provider.h>

#define XXH_INLINE_ALL
#include <xxhash.h>

#include "gpu_system.h"
#include "shader_compiler.h"

REXCVAR_DEFINE_INT32(carbon_gpu_upload_chunk_mb, 32, "CarbonGPU",
                     "Size of each per-frame upload buffer chunk (vertices, indices, constants)")
    .range(8, 256);
REXCVAR_DEFINE_BOOL(carbon_gpu_stats, true, "CarbonGPU",
                    "Log renderer statistics (fps, draws, passes, uploads) every 5 seconds");
REXCVAR_DEFINE_INT32(carbon_gpu_trace_frame, 0, "CarbonGPU",
                     "Log every pass, draw and resolve of this frame number (0 = off)");
REXCVAR_DEFINE_BOOL(carbon_gpu_always_depth_clamp, false, "CarbonGPU",
                    "Clamp depth instead of clipping at the near and far planes in every draw (as "
                    "before v0.6.1). Off: only when the game turns clipping off "
                    "(PA_CL_CLIP_CNTL clip_disable), as the Xenos does. Clamping everything drew "
                    "geometry behind the camera across the screen when a cutscene camera sat "
                    "inside a car (Neville's garage at the start of the career)");
REXCVAR_DEFINE_BOOL(carbon_gpu_user_clip_planes, true, "CarbonGPU",
                    "Honour the game's user clip planes (PA_CL_CLIP_CNTL). In-car cutscenes cut "
                    "away the near side of the car with them; without them the body covers the "
                    "camera (Neville's garage at the start of the career)");
REXCVAR_DEFINE_INT32(carbon_gpu_trace_interval, 0, "CarbonGPU",
                     "Debug: log every pass, draw (with its textures) and resolve of one frame in N "
                     "(0 = off). Use with carbon_gpu_dump_frame_interval at the same N to get the "
                     "picture of each traced frame")
    .range(0, 100000);
REXCVAR_DEFINE_INT32(carbon_gpu_dump_frame_interval, 0, "CarbonGPU",
                     "Save the presented guest frame as carbon_frames/frame_<n>.bmp every N frames "
                     "(0 = off)");
REXCVAR_DEFINE_INT32(carbon_gpu_vertex_arena_mb, 256, "CarbonGPU",
                     "Size of the persistent vertex buffer cache (0 = upload vertices every frame)")
    .range(0, 1024);
REXCVAR_DEFINE_INT32(carbon_gpu_vertex_arena_check_interval, 1, "CarbonGPU",
                     "Frames an unchanged cached vertex page may go between checks (1 = every frame)")
    .range(1, 8);
REXCVAR_DEFINE_BOOL(carbon_gpu_vertex_sparse_check, true, "CarbonGPU",
                    "Check unchanged cached vertex pages by one 64-byte line in eight each frame and "
                    "in full every 8 frames (false = in full every frame)");
REXCVAR_DEFINE_BOOL(carbon_gpu_skip_redundant_resolves, false, "CarbonGPU",
                    "Skip resolves whose source contents, rectangle and parameters match the "
                    "previous resolve into the same destination region (false = always copy)");
REXCVAR_DEFINE_BOOL(carbon_gpu_vertex_ranges, true, "CarbonGPU",
                    "Copy only the part of a vertex buffer the draw's indices reach");
REXCVAR_DEFINE_BOOL(carbon_gpu_vertex_upload_ranges, true, "CarbonGPU",
                    "For vertex buffers that change too often for the arena: check and copy only the "
                    "part the draw's indices reach (false = the whole buffer, as before)");
// Phones and the Switch (about 3.2 GB for the whole title in takeover mode,
// shared with the guest's 512 MB and the driver) get the small budget.
#if defined(__ANDROID__) || defined(__SWITCH__)
REXCVAR_DEFINE_INT32(carbon_gpu_texture_budget_mb, 640, "CarbonGPU",
                     "Texture memory above which least recently used textures are freed")
    .range(64, 8192);
#else
REXCVAR_DEFINE_INT32(carbon_gpu_texture_budget_mb, 3072, "CarbonGPU",
                     "Texture memory above which least recently used textures are freed")
    .range(64, 16384);
#endif
#if defined(__ANDROID__) || defined(__SWITCH__)
REXCVAR_DEFINE_INT32(carbon_gpu_max_anisotropy, 4, "CarbonGPU",
                     "Cap on anisotropic filtering for guest textures (1 = off)")
    .range(1, 16);
#else
REXCVAR_DEFINE_INT32(carbon_gpu_max_anisotropy, 16, "CarbonGPU",
                     "Cap on anisotropic filtering for guest textures (1 = off)")
    .range(1, 16);
#endif
REXCVAR_DEFINE_INT32(carbon_gpu_fps_cap, 0, "CarbonGPU",
                     "Frame rate cap applied when the guest presents (0 = none)")
    .range(0, 240);
REXCVAR_DEFINE_INT32(carbon_gpu_reflection_faces, 6, "CarbonGPU",
                     "Car reflection cube faces redrawn per frame (6 = all, every frame, 0 = none: "
                     "the game overwrites 99.97 % of them before sampling them)")
    .range(0, 6);
REXCVAR_DEFINE_BOOL(carbon_gpu_mirror_half_rate, false, "CarbonGPU",
                    "Redraw the rear-view mirror every other frame");
REXCVAR_DEFINE_BOOL(carbon_gpu_post_census, false, "CarbonGPU",
                    "Debug: every 5 s log the pixel shaders of the screen-space draws (no depth target) "
                    "with their target size and texture reads, to find a post effect's shader");
REXCVAR_DEFINE_BOOL(carbon_gpu_antialiasing, false, "CarbonGPU",
                    "Edge smoothing on the finished frame (in the present pass, about 1 ms at 720p)");
REXCVAR_DEFINE_BOOL(carbon_gpu_motion_blur, true, "CarbonGPU",
                    "The game's speed blur (motion blur in races and with the NOS). false = sharp picture");
REXCVAR_DEFINE_BOOL(carbon_gpu_headlight_guard, true, "CarbonGPU",
                    "Keep the second headlight of the world's light pass (another car's) where it was "
                    "when the game moves it to a different car for a single frame (every ~3 s in races: "
                    "a racer's headlights flashed on the road). false = the game's values");
REXCVAR_DEFINE_BOOL(carbon_gpu_flash_probe, false, "CarbonGPU",
                    "Debug: for the first frames the headlight guard holds, log every shader whose "
                    "constants jump in that frame against the two frames before, and draw count changes");
REXCVAR_DEFINE_STRING(carbon_gpu_skip_ps, "", "CarbonGPU",
                      "Debug: pixel shader hashes (16 hex digits, comma separated) whose draws are "
                      "skipped, to find which pass makes an effect");
REXCVAR_DEFINE_STRING(carbon_gpu_light_watch, "", "CarbonGPU",
                      "Debug: pixel shader hashes (16 hex digits, comma separated). For every frame, the "
                      "distinct pixel shader constant sets (c0-c15) of their draws are written to "
                      "light_watch.bin next to the NRO, with the draw and index counts");
REXCVAR_DEFINE_BOOL(carbon_gpu_bloom, true, "CarbonGPU",
                    "Run the game's bloom blur passes (very heavy on phone GPUs)");
REXCVAR_DEFINE_BOOL(carbon_gpu_async_pipelines, true, "CarbonGPU",
                    "Build new pipelines on worker threads (draws needing them are skipped until ready)");
REXCVAR_DEFINE_INT32(carbon_gpu_render_scale, 100, "CarbonGPU",
                     "Render resolution in percent of the game's (100 = native 1280x720)")
    .range(25, 200);
REXCVAR_DEFINE_BOOL(carbon_gpu_debug_cycle, false, "CarbonGPU",
                    "Debug: every 10 s cycle between normal, skipping small post passes, skipping the main scene, and both");
REXCVAR_DEFINE_BOOL(carbon_gpu_record_thread, true, "CarbonGPU",
                    "Record the Vulkan commands on a thread of their own, off the GPU command thread "
                    "(read at start-up)");
REXCVAR_DEFINE_INT32(carbon_gpu_recorder_core, 1, "CarbonGPU",
                     "Switch: pin the Vulkan recorder thread to this core (0-3); -1 = let Horizon choose "
                     "(read at start-up)")
    .range(-1, 3);
REXCVAR_DEFINE_BOOL(carbon_gpu_ps_timing, false, "CarbonGPU",
                    "Measurement: GPU time per pixel shader in every pass, one frame in 30 "
                    "(logged with the pass statistics)");
REXCVAR_DEFINE_BOOL(carbon_gpu_draw_profile, true, "CarbonGPU",
                    "Log where the renderer thread spends its draw time (state, pipeline, textures, "
                    "indices, vertices, constants, recording) and upload bytes by kind");
REXCVAR_DEFINE_BOOL(carbon_gpu_dump_shaders, false, "CarbonGPU",
                    "Write the generated GLSL of every translated shader to <cache>/carbon_gpu/glsl");

REXCVAR_DEFINE_BOOL(carbon_gpu_nvk_improvements, true, "CarbonGPU",
                    "Switch: ask NVK for nfsmw-nx's draw-path improvements (cheaper state emission, fewer "
                    "constant buffer rebinds, dynamic state shortcuts, pipeline prefetch, dynamic offsets by "
                    "differences). Each checks itself in the driver. false = NVK as before");

#if defined(__ANDROID__)
// librexruntime.so: the app's fps overlay reads these through the JNI bridge.
extern "C" void rex_gpu_report_fps(float fps, float frame_ms, float worst_ms);
#endif
#if defined(__SWITCH__)
// sdk/src/ui/switch_perf.cpp: counter 0 is the game's frames.
extern "C" void RexSwitchPerfCount(unsigned id);

// NVK draw-path improvements from nfsmw-nx's Mesa patch (mesa/mesa-switch-nfsmw.patch, "build 184/186",
// nfsmw-nx docs/mesa.md "The draw path"). They are in the driver this port links, but off until the app
// asks for them, and nfscarbon-nx never did. Each one checks itself inside NVK and switches itself off on
// a mismatch. The structures are a versioned contract (same field order and types as in NVK); weak
// symbols, so a Mesa without the patch leaves them null.
extern "C" {
struct NvkSwitchSet4Counts {
  uint64_t values[9];
};
struct NvkSwitchSet4 {
  int32_t version;
  int32_t requested;
  int32_t environment;
  int32_t switched_off;
  NvkSwitchSet4Counts total;
};
struct NvkSwPart {
  uint64_t calls;
  uint64_t ticks;
};
struct NvkSwImprovement {
  int32_t requested;
  int32_t switched_off;
  uint64_t uses;
  uint64_t validated;
  uint64_t differences;
  uint64_t unchecked;
};
struct NvkSwitchDraw {
  int32_t version;
  int32_t measure;
  int32_t measure_misses;
  int32_t environment;
  uint64_t ticks_per_second;
  NvkSwPart parts[16];
  uint64_t counts[13];
  NvkSwImprovement improvements[5];  // emission, cbufs, dynamic state, (fast set 4, not used), prefetch
};
extern NvkSwitchSet4 nvk_switch_set4 __attribute__((weak));
extern NvkSwitchDraw nvk_switch_dibujo __attribute__((weak));
void vk_switch_precargar_pipeline(VkPipeline pipeline) __attribute__((weak));
}
static_assert(sizeof(NvkSwitchSet4) == 16 + 9 * 8, "must match struct nvk_switch_set4 in NVK");
static_assert(sizeof(NvkSwitchDraw) == 24 + 16 * 16 + 13 * 8 + 5 * 40,
              "must match struct nvk_switch_dibujo in NVK");
#endif

namespace carbon::gpu {
std::atomic<bool> g_paused{false};
}  // namespace carbon::gpu

namespace {

// Replaces 'target' with 'temp'. On Horizon (Switch) a rename fails when the target already exists
// (FS PathAlreadyExists), unlike POSIX, so the first cache file ever written stayed forever: every
// session loaded the 57 KiB pipeline cache of the very first boot and the 2-pipeline warm list,
// recompiled everything again and skipped draws while it did (black countdown, missing road).
void ReplaceFile(const std::filesystem::path& temp, const std::filesystem::path& target) {
  std::error_code ec;
  std::filesystem::rename(temp, target, ec);
  if (ec) {
    std::error_code ec_remove;
    std::filesystem::remove(target, ec_remove);
    ec.clear();
    std::filesystem::rename(temp, target, ec);
  }
  if (ec) {
    REXGPU_WARN("[carbon-gpu] could not replace {}: {}", target.string(), ec.message());
  }
}

}  // namespace

// Called by the app when it goes to the background: the command thread parks at
// the next frame, so the game, the GPU and the SoC go quiet until it returns.
extern "C" REX_GPU_PLUGIN_EXPORT void carbon_gpu_set_paused(int paused) {
  carbon::gpu::g_paused.store(paused != 0, std::memory_order_release);
}

namespace carbon::gpu {

using rex::ui::vulkan::VulkanDevice;

constexpr uint32_t kWarmMagic = 0x4C575043;  // "CPWL"
constexpr uint32_t kWarmVersion = 2;  // 2: PipelineKey::depth_clamp

uint64_t HashBytes(const void* data, size_t size, uint64_t seed) {
  return XXH3_64bits_withSeed(data, size, seed);
}

namespace {

// Writes RGBA8 pixels as a top-down 32-bit BMP.
void WriteBmp(const std::string& path, const uint8_t* rgba, uint32_t width, uint32_t height, bool swap_rb) {
  std::error_code ec;
  std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
  std::ofstream f(path, std::ios::binary);
  if (!f) {
    REXGPU_WARN("[carbon-gpu] could not write {}", path);
    return;
  }
  uint32_t image_size = width * height * 4;
  uint8_t header[54] = {'B', 'M'};
  auto put32 = [&](uint32_t offset, uint32_t v) { std::memcpy(header + offset, &v, 4); };
  put32(2, 54 + image_size);
  put32(10, 54);
  put32(14, 40);
  put32(18, width);
  put32(22, uint32_t(-int32_t(height)));
  header[26] = 1;
  header[28] = 32;
  put32(34, image_size);
  f.write(reinterpret_cast<const char*>(header), sizeof(header));
  std::vector<uint8_t> row(size_t(width) * 4);
  for (uint32_t y = 0; y < height; ++y) {
    const uint8_t* src = rgba + size_t(y) * width * 4;
    for (uint32_t x = 0; x < width; ++x) {
      row[x * 4 + 0] = src[x * 4 + (swap_rb ? 0 : 2)];
      row[x * 4 + 1] = src[x * 4 + 1];
      row[x * 4 + 2] = src[x * 4 + (swap_rb ? 2 : 0)];
      row[x * 4 + 3] = 255;
    }
    f.write(reinterpret_cast<const char*>(row.data()), std::streamsize(row.size()));
  }
  REXGPU_INFO("[carbon-gpu] saved {}", path);
}

// Guest index conversion: byte swap, primitive restart mapping and min/max in one
// vectorizable pass.
template <bool kSwap, bool kRestart>
void ConvertIndices16Impl(const uint16_t* in, uint16_t* out, uint32_t count, uint16_t reset,
                          uint32_t& lo_out, uint32_t& hi_out) {
  uint16_t lo = 0xFFFF, hi = 0;
  for (uint32_t i = 0; i < count; ++i) {
    uint16_t v = in[i];
    if (kSwap) v = __builtin_bswap16(v);
    if (kRestart) {
      const bool is_reset = v == reset;
      out[i] = is_reset ? uint16_t(0xFFFF) : v;
      lo = std::min(lo, is_reset ? uint16_t(0xFFFF) : v);
      hi = std::max(hi, is_reset ? uint16_t(0) : v);
    } else {
      out[i] = v;
      lo = std::min(lo, v);
      hi = std::max(hi, v);
    }
  }
  lo_out = lo;
  hi_out = hi;
}

void ConvertIndices16(const uint8_t* src, uint16_t* out, uint32_t count, bool swap, bool restart,
                      uint32_t reset, uint32_t& lo, uint32_t& hi) {
  const uint16_t* in = reinterpret_cast<const uint16_t*>(src);
  const uint16_t r = uint16_t(reset);
  if (swap) {
    restart ? ConvertIndices16Impl<true, true>(in, out, count, r, lo, hi)
            : ConvertIndices16Impl<true, false>(in, out, count, r, lo, hi);
  } else {
    restart ? ConvertIndices16Impl<false, true>(in, out, count, r, lo, hi)
            : ConvertIndices16Impl<false, false>(in, out, count, r, lo, hi);
  }
}

template <int kMode, bool kRestart>
void ConvertIndices32Impl(const uint32_t* in, uint32_t* out, uint32_t count, uint32_t reset,
                          uint32_t& lo_out, uint32_t& hi_out) {
  uint32_t lo = 0xFFFFFFFFu, hi = 0;
  for (uint32_t i = 0; i < count; ++i) {
    uint32_t v = in[i];
    if (kMode == 1) {
      v = ((v << 8) & 0xFF00FF00u) | ((v >> 8) & 0x00FF00FFu);
    } else if (kMode == 2) {
      v = __builtin_bswap32(v);
    } else if (kMode == 3) {
      v = (v >> 16) | (v << 16);
    }
    v &= 0xFFFFFF;
    if (kRestart) {
      const bool is_reset = v == reset;
      out[i] = is_reset ? 0xFFFFFFFFu : v;
      lo = std::min(lo, is_reset ? 0xFFFFFFFFu : v);
      hi = std::max(hi, is_reset ? 0u : v);
    } else {
      out[i] = v;
      lo = std::min(lo, v);
      hi = std::max(hi, v);
    }
  }
  lo_out = lo;
  hi_out = hi;
}

void ConvertIndices32(const uint8_t* src, uint32_t* out, uint32_t count, xenos::Endian endian,
                      bool restart, uint32_t reset, uint32_t& lo, uint32_t& hi) {
  const uint32_t* in = reinterpret_cast<const uint32_t*>(src);
#define CARBON_CONV32(mode)                                                            restart ? ConvertIndices32Impl<mode, true>(in, out, count, reset, lo, hi)                    : ConvertIndices32Impl<mode, false>(in, out, count, reset, lo, hi)
  switch (endian) {
    case xenos::Endian::k8in16:
      CARBON_CONV32(1);
      break;
    case xenos::Endian::k8in32:
      CARBON_CONV32(2);
      break;
    case xenos::Endian::k16in32:
      CARBON_CONV32(3);
      break;
    default:
      CARBON_CONV32(0);
      break;
  }
#undef CARBON_CONV32
}

// Called ~10 times per draw (draw timers and the phase profile). On the Switch it reads the
// 19.2 MHz system counter directly: steady_clock::now() was 2.3 % of the renderer thread's samples
// in Race Wars (~5000 draws per frame).
double NowSeconds() {
#if defined(__SWITCH__) && defined(__aarch64__)
  uint64_t ticks;
  asm volatile("mrs %0, cntpct_el0" : "=r"(ticks));
  return double(ticks) * (1.0 / 19200000.0);
#else
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
#endif
}

std::filesystem::path g_glsl_dump_dir;

}  // namespace

struct Renderer::PipelineKey {
  VkShaderModule vs;
  VkShaderModule ps;
  uint32_t vs_textures;
  uint32_t ps_textures;
  uint32_t color_formats[4];
  uint32_t depth_format;
  uint32_t topology;
  uint32_t primitive_restart;
  uint32_t cull_mode;
  uint32_t front_face;
  uint32_t polygon_mode;
  uint32_t depth_bias;
  uint32_t depth_test;
  uint32_t depth_write;
  uint32_t depth_compare;
  uint32_t stencil_test;
  uint32_t stencil_front[4];  // fail, pass, depth fail, compare
  uint32_t stencil_back[4];
  uint32_t blend[4][7];  // enable, src color, dst color, op color, src alpha, dst alpha, op alpha
  uint32_t write_mask[4];
  uint32_t alpha_to_coverage;
  uint32_t depth_clamp;
  uint32_t reserved = 0;  // keeps the key free of padding (hashed as bytes)
};

Renderer::Renderer() = default;

Renderer::~Renderer() = default;

bool Renderer::Initialize(GpuSystem* system, rex::ui::vulkan::VulkanProvider* provider,
                          rex::ui::Presenter* presenter, rex::memory::Memory* memory) {
  system_ = system;
  provider_ = provider;
  presenter_ = presenter;
  memory_ = memory;
  physical_base_ = memory_->TranslatePhysical<uint8_t*>(0);
  vulkan_device_ = provider->vulkan_device();
  vk_device_ = vulkan_device_->device();
  const auto& dfn = vulkan_device_->functions();
  const auto& props = vulkan_device_->properties();

  if (!props.dynamicRendering) {
    REXGPU_ERROR("[carbon-gpu] the Vulkan device lacks dynamic rendering (Vulkan 1.3)");
    return false;
  }

  allocator_ = rex::ui::vulkan::CreateVmaAllocator(vulkan_device_, true);
  if (!allocator_) {
    return false;
  }
  ubo_alignment_ = std::max<VkDeviceSize>(props.minUniformBufferOffsetAlignment, 16);
  storage_alignment_ = std::max<VkDeviceSize>(props.minStorageBufferOffsetAlignment, 16);
  texture_budget_bytes_ = uint64_t(REXCVAR_GET(carbon_gpu_texture_budget_mb)) << 20;
  max_anisotropy_ = float(REXCVAR_GET(carbon_gpu_max_anisotropy));
  res_scale_ = float(REXCVAR_GET(carbon_gpu_render_scale)) / 100.0f;
  bloom_enabled_ = REXCVAR_GET(carbon_gpu_bloom);
  fps_cap_ = REXCVAR_GET(carbon_gpu_fps_cap);
  reflection_faces_ = REXCVAR_GET(carbon_gpu_reflection_faces);
  mirror_half_rate_ = REXCVAR_GET(carbon_gpu_mirror_half_rate);
  chunk_size_ = VkDeviceSize(REXCVAR_GET(carbon_gpu_upload_chunk_mb)) << 20;
  chunk_size_ = std::min<VkDeviceSize>(chunk_size_, props.maxStorageBufferRange);

  // BC texture support decides whether DXT is uploaded compressed.
  {
    const auto& ifn = vulkan_device_->vulkan_instance()->functions();
    VkFormatProperties fp = {};
    ifn.vkGetPhysicalDeviceFormatProperties(vulkan_device_->physical_device(),
                                            VK_FORMAT_BC3_UNORM_BLOCK, &fp);
    bc_supported_ = (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) != 0;
  }

  // Set 0: VS constants, PS constants, draw constants, vertex data.
  {
    VkDescriptorSetLayoutBinding b[5] = {};
    for (uint32_t i = 0; i < 3; ++i) {
      b[i].binding = i;
      b[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
      b[i].descriptorCount = 1;
      b[i].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    b[3].binding = 3;
    b[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    b[3].descriptorCount = 1;
    b[3].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    b[4] = b[3];
    b[4].binding = 4;
    VkDescriptorSetLayoutCreateInfo ci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    ci.bindingCount = 5;
    ci.pBindings = b;
    if (dfn.vkCreateDescriptorSetLayout(vk_device_, &ci, nullptr, &set0_layout_) != VK_SUCCESS) {
      return false;
    }
    VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 3 * 256},
                                     {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 512}};
    VkDescriptorPoolCreateInfo pci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.maxSets = 256;
    pci.poolSizeCount = 2;
    pci.pPoolSizes = sizes;
    if (dfn.vkCreateDescriptorPool(vk_device_, &pci, nullptr, &set0_pool_) != VK_SUCCESS) {
      return false;
    }
  }
  if (!CreateVertexArena()) {
    return false;
  }

  // Frames.
  for (Frame& f : frames_) {
    VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pci.queueFamilyIndex = vulkan_device_->queue_family_graphics_compute();
    if (dfn.vkCreateCommandPool(vk_device_, &pci, nullptr, &f.pool) != VK_SUCCESS) {
      return false;
    }
    VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = f.pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 2;
    VkCommandBuffer cbs[2];
    if (dfn.vkAllocateCommandBuffers(vk_device_, &ai, cbs) != VK_SUCCESS) {
      return false;
    }
    f.upload_cb = cbs[0];
    f.cb = cbs[1];
    VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (dfn.vkCreateFence(vk_device_, &fci, nullptr, &f.fence) != VK_SUCCESS) {
      return false;
    }
    VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 65536},
                                     {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 256}};
    VkDescriptorPoolCreateInfo dpci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpci.maxSets = 16384;
    dpci.poolSizeCount = 2;
    dpci.pPoolSizes = sizes;
    if (dfn.vkCreateDescriptorPool(vk_device_, &dpci, nullptr, &f.descriptor_pool) !=
        VK_SUCCESS) {
      return false;
    }
  }

  {
    const auto& ifn = vulkan_device_->vulkan_instance()->functions();
    VkPhysicalDeviceProperties pdp = {};
    ifn.vkGetPhysicalDeviceProperties(vulkan_device_->physical_device(), &pdp);
    ts_period_ns_ = pdp.limits.timestampPeriod;
#if defined(__SWITCH__)
    // NVK reports 1 ns per tick, but on the Switch the GPU timer counts at 614.4 MHz (the rate
    // Horizon programs; emulators convert with the same 384/625). Measured: with 1 ns, "gpu time
    // per frame" plus the idle gap between frames came to 0.61 of the frame time in GPU-bound
    // stretches (28.4 against 46.5 ms); scaled, they match.
    if (ts_period_ns_ == 1.0f) {
      ts_period_ns_ = float(1e9 / 614.4e6);
      REXGPU_INFO("[carbon-gpu] GPU timestamps: {:.4f} ns per tick (614.4 MHz timer)", ts_period_ns_);
    }
#endif
    pfn_write_timestamp_ = reinterpret_cast<PFN_vkCmdWriteTimestamp>(
        ifn.vkGetDeviceProcAddr(vk_device_, "vkCmdWriteTimestamp"));
    pfn_get_query_results_ = reinterpret_cast<PFN_vkGetQueryPoolResults>(
        ifn.vkGetDeviceProcAddr(vk_device_, "vkGetQueryPoolResults"));
    if (!rec_.Init(ifn.vkGetDeviceProcAddr, vk_device_, REXCVAR_GET(carbon_gpu_record_thread),
                   REXCVAR_GET(carbon_gpu_recorder_core))) {
      REXGPU_ERROR("[carbon-gpu] command recorder: a vkCmd entry point is missing");
      return false;
    }
    REXGPU_INFO("[carbon-gpu] Vulkan commands recorded {}{}",
                rec_.threaded() ? "on a thread of their own" : "on the command thread",
                REXCVAR_GET(carbon_gpu_recorder_core) >= 0
                    ? fmt::format(", pinned to core {}", REXCVAR_GET(carbon_gpu_recorder_core))
                    : std::string());
    if (ts_period_ns_ > 0.0f && pfn_write_timestamp_ && pfn_get_query_results_) {
      for (uint32_t i = 0; i < kFramesInFlight; ++i) {
        VkQueryPoolCreateInfo qci = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qci.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qci.queryCount = kMaxStamps;
        if (dfn.vkCreateQueryPool(vk_device_, &qci, nullptr, &ts_pool_[i]) != VK_SUCCESS) {
          ts_pool_[i] = VK_NULL_HANDLE;
        }
        qci.queryCount = kPsStamps;
        if (dfn.vkCreateQueryPool(vk_device_, &qci, nullptr, &ps_pool_[i]) != VK_SUCCESS) {
          ps_pool_[i] = VK_NULL_HANDLE;
        }
      }
    }
  }
  {
    VkPipelineCacheCreateInfo ci = {VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    dfn.vkCreatePipelineCache(vk_device_, &ci, nullptr, &pipeline_cache_);
  }
  if (REXCVAR_GET(carbon_gpu_async_pipelines)) {
    for (int i = 0; i < 2; ++i) {
      pipeline_workers_.emplace_back([this]() { PipelineWorker(); });
    }
  }

  compiler_ = std::make_unique<ShaderCompiler>();
  texture_set_layouts_.assign(65, VK_NULL_HANDLE);

  null_ps_module_ = CreateModuleFromGlsl(BuildNullPixelShaderGlsl(), false, "null PS");
  if (!null_ps_module_) {
    return false;
  }
  CreateNullTextures();
  if (!CreateResolvePipelines() || !CreatePresentPipeline()) {
    return false;
  }

  REXGPU_INFO("[carbon-gpu] Vulkan device '{}', BC textures {}, upload chunk {} MiB",
              props.deviceName, bc_supported_ ? "native" : "decoded on CPU", chunk_size_ >> 20);
  stats_start_ = NowSeconds();
  return true;
}

void Renderer::InitializeShaderStorage(const std::filesystem::path& cache_root,
                                       uint32_t title_id) {
  std::filesystem::path dir = cache_root / "carbon_gpu";
  compiler_->SetCacheDirectory(dir / "spirv");
  if (REXCVAR_GET(carbon_gpu_dump_shaders)) {
    g_glsl_dump_dir = dir / "glsl";
    std::error_code ec;
    std::filesystem::create_directories(g_glsl_dump_dir, ec);
  }
  const auto& props = vulkan_device_->properties();
  char name[96];
  std::snprintf(name, sizeof(name), "%08X.%04X-%04X-%08X.vkpc", title_id, props.vendorID,
                props.deviceID, props.driverVersion);
  pipeline_cache_path_ = dir / name;
  {
    char warm_name[32];
    std::snprintf(warm_name, sizeof(warm_name), "%08X.pipelines", title_id);
    warm_path_ = dir / warm_name;
    // Appends the records of one list that are not known yet; returns how many it added.
    auto load_list = [&](const std::filesystem::path& path) -> size_t {
      std::ifstream warm(path, std::ios::binary | std::ios::ate);
      if (!warm) {
        return 0;
      }
      std::vector<uint8_t> data(size_t(warm.tellg()));
      warm.seekg(0);
      warm.read(reinterpret_cast<char*>(data.data()), std::streamsize(data.size()));
      uint32_t header[3] = {};
      if (data.size() >= sizeof(header)) {
        std::memcpy(header, data.data(), sizeof(header));
      }
      if (header[0] != kWarmMagic || header[1] != kWarmVersion ||
          header[2] != sizeof(PipelineKey) ||
          (data.size() - sizeof(header)) % sizeof(PipelineKey) != 0) {
        REXGPU_WARN("[carbon-gpu] {}: not a pipeline list of this version, ignored", path.string());
        return 0;
      }
      size_t added = 0;
      std::lock_guard<std::mutex> lock(warm_mutex_);
      for (size_t i = sizeof(header); i < data.size(); i += sizeof(PipelineKey)) {
        if (warm_seen_.insert(HashBytes(data.data() + i, sizeof(PipelineKey))).second) {
          warm_records_.insert(warm_records_.end(), data.begin() + i,
                               data.begin() + i + sizeof(PipelineKey));
          ++added;
        }
      }
      return added;
    };
    const size_t own = load_list(warm_path_);
    // The shader pack of the release (shaders/ next to the NRO, made by the installer page): its list
    // joins this console's own, and its SPIR-V is read when the cache does not have a shader yet, so
    // the pipelines of scenes never seen here are built at start too.
    const std::filesystem::path shipped = rex::filesystem::GetExecutableFolder() / "shaders";
    size_t from_pack = 0;
    if (std::filesystem::exists(shipped / warm_name)) {
      compiler_->SetShippedDirectory(shipped / "spirv");
      from_pack = load_list(shipped / warm_name);
      if (from_pack) {
        std::lock_guard<std::mutex> lock(warm_mutex_);
        warm_dirty_ = true;  // the joined list is saved, the pack itself is never written
      }
      REXGPU_INFO("[carbon-gpu] shader pack: {} pipelines not yet in this console's list ({})",
                  from_pack, shipped.string());
    }
    if (own + from_pack) {
      warmup_pending_ = true;
    }
  }
  std::ifstream in(pipeline_cache_path_, std::ios::binary | std::ios::ate);
  if (in && pipelines_.empty()) {
    std::vector<char> data(size_t(in.tellg()));
    in.seekg(0);
    in.read(data.data(), std::streamsize(data.size()));
    const auto& dfn = vulkan_device_->functions();
    VkPipelineCacheCreateInfo ci = {VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    ci.initialDataSize = data.size();
    ci.pInitialData = data.data();
    VkPipelineCache cache = VK_NULL_HANDLE;
    if (dfn.vkCreatePipelineCache(vk_device_, &ci, nullptr, &cache) == VK_SUCCESS) {
      dfn.vkDestroyPipelineCache(vk_device_, pipeline_cache_, nullptr);
      pipeline_cache_ = cache;
      REXGPU_INFO("[carbon-gpu] loaded pipeline cache ({} KiB)", data.size() >> 10);
    }
  }
}

#if defined(__ANDROID__)
void Renderer::InitAdpf() {
  // libandroid.so is always loaded; RTLD_NOLOAD avoids a dlopen ref count.
  void* lib = dlopen("libandroid.so", RTLD_NOW | RTLD_NOLOAD);
  if (!lib) {
    lib = dlopen("libandroid.so", RTLD_NOW);  // fallback: load it ourselves
    if (!lib) return;
  }

  using GetManagerFn    = void* (*)(void);
  using CreateSessionFn = void* (*)(void*, const int32_t*, size_t, int64_t);

  const auto get_mgr    = reinterpret_cast<GetManagerFn>(dlsym(lib, "APerformanceHint_getManager"));
  const auto create_ses = reinterpret_cast<CreateSessionFn>(dlsym(lib, "APerformanceHintManager_createSession"));
  adpf_report_fn_       = reinterpret_cast<decltype(adpf_report_fn_)>(
      dlsym(lib, "APerformanceHintSession_reportActualWorkDuration"));
  adpf_update_fn_       = reinterpret_cast<decltype(adpf_update_fn_)>(
      dlsym(lib, "APerformanceHintSession_updateTargetWorkDuration"));

  if (!get_mgr || !create_ses || !adpf_report_fn_ || !adpf_update_fn_) {
    // API < 33, or symbols not present — no-op gracefully.
    adpf_report_fn_ = nullptr;
    adpf_update_fn_ = nullptr;
    return;
  }

  void* mgr = get_mgr();
  if (!mgr) return;

  // Target: fps_cap_ if set, otherwise 60 fps as a reasonable default.
  const int64_t target_ns = fps_cap_ > 0 ? int64_t(1e9 / fps_cap_) : int64_t(16'666'667LL);
  const int32_t tid = static_cast<int32_t>(gettid());
  adpf_session_ = create_ses(mgr, &tid, 1, target_ns);
  adpf_last_cap_ = fps_cap_;

  if (adpf_session_) {
    REXGPU_INFO("[carbon-gpu] ADPF hint session created (target {:.2f} ms, tid {})",
                double(target_ns) / 1e6, tid);
  }
}
#endif

void Renderer::SavePipelineCache() {
  if (pipeline_cache_path_.empty() || !pipeline_cache_) {
    return;
  }
  const auto& dfn = vulkan_device_->functions();
  size_t size = 0;
  if (dfn.vkGetPipelineCacheData(vk_device_, pipeline_cache_, &size, nullptr) != VK_SUCCESS ||
      !size) {
    return;
  }
  std::vector<char> data(size);
  if (dfn.vkGetPipelineCacheData(vk_device_, pipeline_cache_, &size, data.data()) != VK_SUCCESS) {
    return;
  }
  std::error_code ec;
  std::filesystem::create_directories(pipeline_cache_path_.parent_path(), ec);
  // Written aside and renamed, so a kill mid-write never leaves a broken cache.
  std::filesystem::path temp = pipeline_cache_path_;
  temp += ".tmp";
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out.write(data.data(), std::streamsize(size));
    if (!out) {
      return;
    }
  }
  ReplaceFile(temp, pipeline_cache_path_);
  REXGPU_INFO("[carbon-gpu] saved pipeline cache ({} KiB)", size >> 10);
}

void Renderer::Shutdown() {
  if (!vk_device_) {
    return;
  }
  rec_.Shutdown();
  const auto& dfn = vulkan_device_->functions();
  for (Frame& f : frames_) {
    if (f.submitted) {
      dfn.vkWaitForFences(vk_device_, 1, &f.fence, VK_TRUE, UINT64_MAX);
      f.submitted = false;
    }
    for (auto& fn : f.deferred_destroy) fn();
    f.deferred_destroy.clear();
  }
  {
    std::lock_guard<std::mutex> lock(pipeline_mutex_);
    pipeline_stop_ = true;
  }
  pipeline_cv_.notify_all();
  for (std::thread& worker : pipeline_workers_) {
    worker.join();
  }
  pipeline_workers_.clear();
  SavePipelineCache();
  // The process is exiting; the device and allocator die with the provider.
}

// Pins the GPU command thread to one core (1 by default, with the recorder; see
// nfscarbon_preparer_core in app/src/frame_handoff_hook.cpp for the measurement). Horizon moves a woken thread to
// another core only when that core is idle, so with all four cores busy the command thread
// (0x2C) can wait behind the audio mixer (0x2A) on a shared core: a Race Wars start at stock
// clocks had a 1.9 s frame with 38 ms of draws and no command processor idle time. Pinning it
// and the mixer (nfscarbon_audio_mixer_core) to different cores keeps them apart; a pinned
// thread can still wait if its own core saturates, hence the test cvar.
REXCVAR_DEFINE_INT32(carbon_gpu_command_core, 1, "CarbonGPU",
                     "Switch: pin the GPU command thread to this core (0-3); -1 = let Horizon choose")
    .range(-1, 3);

#if defined(__SWITCH__)
extern "C" bool RexSwitchPinCurrentThreadToCore(int core);
#endif

void Renderer::OnCommandThreadStart() {
#if defined(__SWITCH__)
  const int32_t core = REXCVAR_GET(carbon_gpu_command_core);
  if (core >= 0) {
    const bool ok = RexSwitchPinCurrentThreadToCore(core);
    REXGPU_INFO("[carbon-gpu] command thread pinned to core {}: {}", core, ok ? "ok" : "refused");
  }
#endif
}

void Renderer::OnCommandThreadStop() {
  if (frame_open_) {
    EndFrame(false, nullptr);
  }
}

// ---------------------------------------------------------------------------
// Frames and uploads
// ---------------------------------------------------------------------------

bool Renderer::BeginFrame() {
  if (frame_open_) {
    return true;
  }
  const auto& dfn = vulkan_device_->functions();
  Frame& f = frame();
  if (f.submitted) {
    double t0 = NowSeconds();
    dfn.vkWaitForFences(vk_device_, 1, &f.fence, VK_TRUE, UINT64_MAX);
    stats_.fence_s += NowSeconds() - t0;
    dfn.vkResetFences(vk_device_, 1, &f.fence);
    f.submitted = false;
    ReadGpuStamps(frame_index_);
    ReadPsStamps(frame_index_);
  }
  if (arena_reset_pending_) {
    // The arena is full: wait until no frame in flight reads it, then start over.
    for (Frame& other : frames_) {
      if (&other != &f && other.submitted) {
        dfn.vkWaitForFences(vk_device_, 1, &other.fence, VK_TRUE, UINT64_MAX);
      }
    }
    REXGPU_INFO("[carbon-gpu] vertex arena full ({} MiB, {} buffers): starting over",
                arena_used_ >> 20, arena_live_);
    ArenaClear();
    arena_used_ = 0;
    arena_reset_pending_ = false;
  }
  for (auto& fn : f.deferred_destroy) fn();
  f.deferred_destroy.clear();
  for (uint32_t c : f.chunks) {
    free_chunks_.push_back(c);
  }
  f.chunks.clear();
  dfn.vkResetDescriptorPool(vk_device_, f.descriptor_pool, 0);
  ++set_cache_stamp_;
  ++texture_bind_epoch_;
  cmd_ = CmdCache();
  if (warmup_pending_.exchange(false)) {
    RunPipelineWarmup();
  }
  cube_face_in_frame_ = 0;
  skip_resolve_rt_ = nullptr;
  rec_.Drain();  // nothing may still be recording into this pool's command buffers
  dfn.vkResetCommandPool(vk_device_, f.pool, 0);
  VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  dfn.vkBeginCommandBuffer(f.upload_cb, &bi);
  dfn.vkBeginCommandBuffer(f.cb, &bi);
  ts_count_[frame_index_] = 0;
  ts_valid_[frame_index_] = false;
  if (ts_pool_[frame_index_]) {
    rec_.ResetQueryPool(f.cb, ts_pool_[frame_index_], 0, kMaxStamps);
    GpuStamp(kTagStart);
  }
  ps_count_[frame_index_] = 0;
  ps_open_ = false;
  ps_active_[frame_index_] = ps_pool_[frame_index_] && REXCVAR_GET(carbon_gpu_ps_timing) &&
                             frame_number_ % 30 == 0;
  if (ps_active_[frame_index_]) {
    rec_.ResetQueryPool(f.cb, ps_pool_[frame_index_], 0, kPsStamps);
  }
  f.number = frame_number_;
  frame_open_ = true;
  tracing_ = (REXCVAR_GET(carbon_gpu_trace_frame) > 0 &&
              frame_number_ == uint64_t(REXCVAR_GET(carbon_gpu_trace_frame))) ||
             (REXCVAR_GET(carbon_gpu_trace_interval) > 0 &&
              frame_number_ % uint64_t(REXCVAR_GET(carbon_gpu_trace_interval)) == 0);
  if (tracing_) {
    REXGPU_WARN("[carbon-gpu] ---- trace of frame {} ----", frame_number_);
  }
  if (frame_number_ % 30 == 0) {
    EvictResources();
  }
  current_chunk_ = UINT32_MAX;
  chunk_offset_ = 0;
  ++vertex_upload_stamp_;
  vertex_upload_cache_chunk_ = UINT32_MAX;
  last_constant_chunk_[0] = last_constant_chunk_[1] = UINT32_MAX;
  return true;
}

void Renderer::UpdateNvkImprovements() {
#if defined(__SWITCH__)
  const bool want = REXCVAR_GET(carbon_gpu_nvk_improvements);
  NvkSwitchDraw* const draw = &nvk_switch_dibujo;
  NvkSwitchSet4* const set4 = &nvk_switch_set4;
  const bool have_draw = draw != nullptr && draw->version == 1;
  const bool have_set4 = set4 != nullptr && set4->version == 1;
  if (!nvk_improvements_logged_) {
    nvk_improvements_logged_ = true;
    REXGPU_INFO("[carbon-gpu] NVK draw-path improvements: {} (draw contract {}, set by differences {})",
                want ? "requested" : "off", have_draw ? "present" : "MISSING",
                have_set4 ? "present" : "MISSING");
  }
  if (have_draw) {
    static constexpr int kUsed[4] = {0, 1, 2, 4};
    for (int m : kUsed) {
      __atomic_store_n(&draw->improvements[m].requested, want ? 1 : 0, __ATOMIC_RELAXED);
    }
    static constexpr const char* kNames[5] = {"emission", "cbufs", "dynamic state", "fast set 4", "prefetch"};
    for (int m : kUsed) {
      if (!(nvk_off_reported_ & (1u << m)) &&
          __atomic_load_n(&draw->improvements[m].switched_off, __ATOMIC_RELAXED) != 0) {
        nvk_off_reported_ |= 1u << m;
        REXGPU_ERROR("[carbon-gpu] NVK improvement '{}' switched itself off: its check saw a difference "
                     "(details in rex_stderr.log); NVK does it as before",
                     kNames[m]);
      }
    }
  }
  nvk_prefetch_ = want && have_draw && vk_switch_precargar_pipeline != nullptr;
  if (have_set4) {
    __atomic_store_n(&set4->requested, want ? 1 : 0, __ATOMIC_RELAXED);
    if (!(nvk_off_reported_ & 0x100u) && __atomic_load_n(&set4->switched_off, __ATOMIC_RELAXED) != 0) {
      nvk_off_reported_ |= 0x100u;
      REXGPU_ERROR("[carbon-gpu] NVK dynamic offsets by differences switched itself off: its check saw a "
                   "difference (details in rex_stderr.log)");
    }
  }
#endif
}

void Renderer::EndFrame(bool present, const std::function<void(VkCommandBuffer)>& present_fn) {
  if (!frame_open_) {
    BeginFrame();
  }
  UpdateNvkImprovements();
  EndRendering();
  const auto& dfn = vulkan_device_->functions();
  Frame& f = frame();
  if (present && present_fn) {
    present_fn(f.cb);
  }
  GpuStamp(kTagEnd);
  ts_valid_[frame_index_] = true;
  // Everything recorded must be in the command buffers before they end.
  rec_.Drain();
  const double submit_start = NowSeconds();
  dfn.vkEndCommandBuffer(f.upload_cb);
  dfn.vkEndCommandBuffer(f.cb);
  VkCommandBuffer cbs[2] = {f.upload_cb, f.cb};
  VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
  si.commandBufferCount = 2;
  si.pCommandBuffers = cbs;
  {
    auto queue = vulkan_device_->AcquireQueue(vulkan_device_->queue_family_graphics_compute(), 0);
    VkResult r = dfn.vkQueueSubmit(queue.queue(), 1, &si, f.fence);
    if (r != VK_SUCCESS) {
      REXGPU_ERROR("[carbon-gpu] vkQueueSubmit failed: {}", int(r));
    }
  }
  stats_.submit_s += NowSeconds() - submit_start;
  f.submitted = true;
  frame_open_ = false;
  frame_index_ = (frame_index_ + 1) % kFramesInFlight;
  ++frame_number_;
}

bool Renderer::AcquireChunk() {
  uint32_t index;
  if (!free_chunks_.empty()) {
    index = free_chunks_.back();
    free_chunks_.pop_back();
  } else {
    UploadChunk chunk;
    chunk.size = chunk_size_;
    VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = chunk.size;
    bci.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VmaAllocationCreateInfo aci = {};
    aci.usage = VMA_MEMORY_USAGE_AUTO;
    aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo info = {};
    if (vmaCreateBuffer(allocator_, &bci, &aci, &chunk.buffer, &chunk.allocation, &info) !=
        VK_SUCCESS) {
      REXGPU_ERROR("[carbon-gpu] failed to allocate a {} MiB upload chunk", chunk.size >> 20);
      return false;
    }
    chunk.mapped = static_cast<uint8_t*>(info.pMappedData);
    // Descriptor set 0 over this chunk.
    const auto& dfn = vulkan_device_->functions();
    VkDescriptorSetAllocateInfo dai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    dai.descriptorPool = set0_pool_;
    dai.descriptorSetCount = 1;
    dai.pSetLayouts = &set0_layout_;
    if (dfn.vkAllocateDescriptorSets(vk_device_, &dai, &chunk.set0) != VK_SUCCESS) {
      return false;
    }
    VkDescriptorBufferInfo bufs[5] = {{chunk.buffer, 0, 4096},
                                      {chunk.buffer, 0, 4096},
                                      {chunk.buffer, 0, sizeof(DrawConstants)},
                                      {chunk.buffer, 0, VK_WHOLE_SIZE},
                                      {arena_buffer_ ? arena_buffer_ : chunk.buffer, 0,
                                       VK_WHOLE_SIZE}};
    VkWriteDescriptorSet w[5] = {};
    for (uint32_t i = 0; i < 5; ++i) {
      w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      w[i].dstSet = chunk.set0;
      w[i].dstBinding = i;
      w[i].descriptorCount = 1;
      w[i].descriptorType =
          i < 3 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
      w[i].pBufferInfo = &bufs[i];
    }
    dfn.vkUpdateDescriptorSets(vk_device_, 5, w, 0, nullptr);
    upload_chunks_.push_back(chunk);
    index = uint32_t(upload_chunks_.size() - 1);
  }
  frame().chunks.push_back(index);
  current_chunk_ = index;
  chunk_offset_ = 0;
  return true;
}

void Renderer::ReserveUpload(VkDeviceSize bytes) {
  if (current_chunk_ == UINT32_MAX || chunk_offset_ + bytes + 1024 > chunk_size_) {
    AcquireChunk();
  }
}

Renderer::UploadAllocation Renderer::Upload(VkDeviceSize size, VkDeviceSize alignment) {
  if (current_chunk_ == UINT32_MAX) {
    AcquireChunk();
  }
  VkDeviceSize offset = AlignUp64(chunk_offset_, alignment);
  if (offset + size > chunk_size_) {
    AcquireChunk();
    offset = 0;
  }
  UploadChunk& c = upload_chunks_[current_chunk_];
  chunk_offset_ = offset + size;
  stats_.upload_bytes += size;
  stats_.upload_kind_bytes[upload_kind_ < 5 ? upload_kind_ : 4] += size;
  return {c.mapped + offset, c.buffer, offset, current_chunk_};
}

VkDescriptorSet Renderer::AllocateDescriptorSet(VkDescriptorSetLayout layout) {
  const auto& dfn = vulkan_device_->functions();
  VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  ai.descriptorPool = frame().descriptor_pool;
  ai.descriptorSetCount = 1;
  ai.pSetLayouts = &layout;
  VkDescriptorSet set = VK_NULL_HANDLE;
  if (dfn.vkAllocateDescriptorSets(vk_device_, &ai, &set) != VK_SUCCESS) {
    return VK_NULL_HANDLE;
  }
  return set;
}

void Renderer::TransitionImage(VkCommandBuffer cb, VkImage image, VkImageAspectFlags aspect,
                               VkImageLayout& layout, VkImageLayout new_layout, uint32_t levels,
                               uint32_t layers) {
  if (layout == new_layout) {
    return;
  }
  const auto& dfn = vulkan_device_->functions();
  VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
  b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  b.oldLayout = layout;
  b.newLayout = new_layout;
  b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = {aspect, 0, levels, 0, layers};
  rec_.ImageBarrier(cb, b);
  layout = new_layout;
}

// ---------------------------------------------------------------------------
// Rendering instances
// ---------------------------------------------------------------------------

void Renderer::EndRendering() {
  if (!rendering_) {
    return;
  }
  if (ps_open_) {
    PsStamp(0);  // closes the last shader's span
    ps_open_ = false;
  }
  rec_.EndRendering(frame().cb);
  StampInfo info;
  info.width = current_pass_.width;
  info.height = current_pass_.height;
  info.draws = pass_draws_;
  info.ps_hash = pass_ps_hash_;
  info.vs_hash = pass_vs_hash_;
  info.depth = current_pass_.depth != nullptr;
  for (uint32_t i = 0; i < 4; ++i) {
    if (current_pass_.color[i]) {
      ++info.colors;
      if (!info.format) info.format = uint32_t(current_pass_.color[i]->format);
    }
  }
  if (pass_box_valid_) std::copy(pass_box_, pass_box_ + 4, info.box);
  info.color_id = current_pass_.color[0] ? uint32_t(current_pass_.color[0]->edram_base) : 0xFFFF;
  info.depth_id = current_pass_.depth ? uint32_t(current_pass_.depth->edram_base) : 0xFFFF;
  pass_draws_ = 0;
  pass_box_valid_ = false;
  GpuStamp(current_pass_.depth ? kTagScenePass : kTagOtherPass, &info);
  rendering_ = false;
  current_pass_ = PassState();
}

void Renderer::GpuStamp(GpuTag tag, const StampInfo* info) {
  VkQueryPool pool = ts_pool_[frame_index_];
  uint32_t& n = ts_count_[frame_index_];
  if (!pool || n >= kMaxStamps) {
    return;
  }
  rec_.WriteTimestamp(frame().cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, pool, n);
  ts_tag_[frame_index_][n] = tag;
  ts_info_[frame_index_][n] = info ? *info : StampInfo();
  ++n;
}

void Renderer::PsStamp(uint64_t hash) {
  uint32_t& n = ps_count_[frame_index_];
  if (n >= kPsStamps) return;
  rec_.WriteTimestamp(frame().cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, ps_pool_[frame_index_], n);
  ps_stamp_hash_[frame_index_][n] = hash;
  ps_stamp_draws_[frame_index_][n] = 0;
  ++n;
}

void Renderer::ReadPsStamps(uint32_t slot) {
  const uint32_t n = ps_count_[slot];
  if (!ps_active_[slot] || n < 2) return;
  ps_active_[slot] = false;
  uint64_t results[kPsStamps];
  if (pfn_get_query_results_(vk_device_, ps_pool_[slot], 0, n, sizeof(uint64_t) * n, results,
                             sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) {
    return;
  }
  for (uint32_t i = 0; i + 1 < n; ++i) {
    if (!ps_stamp_hash_[slot][i]) continue;
    const double dt = double(results[i + 1] - results[i]) * ts_period_ns_ * 1e-9;
    if (dt <= 0.0 || dt > 1.0) continue;
    PsTime& p = ps_stamp_big_[slot][i]
                    ? ps_time_[ps_stamp_hash_[slot][i]]
                    : ps_time_other_[{ps_stamp_hash_[slot][i], ps_stamp_dims_[slot][i]}];
    p.seconds += dt;
    p.draws += ps_stamp_draws_[slot][i];
  }
  ++ps_frames_;
}

void Renderer::ReadGpuStamps(uint32_t slot) {
  VkQueryPool pool = ts_pool_[slot];
  uint32_t n = ts_count_[slot];
  if (!pool || !ts_valid_[slot] || n < 2) {
    return;
  }
  uint64_t results[kMaxStamps];
  if (pfn_get_query_results_(vk_device_, pool, 0, n, sizeof(uint64_t) * n, results,
                             sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) {
    return;
  }
  double total = double(results[n - 1] - results[0]) * ts_period_ns_ * 1e-9;
  if (total <= 0.0 || total > 1.0) {
    return;
  }
  stats_.gpu_total_s += total;
  ++stats_.gpu_frames;
  // Frames are read in order: the gap from the previous frame's end to this one's start is time
  // the GPU had nothing of ours to run (or ran someone else's submissions, e.g. the presenter's).
  if (gpu_last_end_frame_ && frames_[slot].number == gpu_last_end_frame_ + 1 &&
      results[0] > gpu_last_end_ts_) {
    const double gap = double(results[0] - gpu_last_end_ts_) * ts_period_ns_ * 1e-9;
    if (gap < 1.0) {
      stats_.gpu_gap_s += gap;
      stats_.gpu_gap_max_s = std::max(stats_.gpu_gap_max_s, gap);
      ++stats_.gpu_gaps;
    }
  }
  gpu_last_end_ts_ = results[n - 1];
  gpu_last_end_frame_ = frames_[slot].number;
  gpu_ms_hist_.push_back(float(total * 1000.0));
  for (uint32_t i = 1; i < n; ++i) {
    double dt = double(results[i] - results[i - 1]) * ts_period_ns_ * 1e-9;
    if (dt > 0.0 && dt < 1.0) {
      stats_.gpu_tag_s[ts_tag_[slot][i]] += dt;
      uint8_t tag = ts_tag_[slot][i];
      if (tag == kTagScenePass || tag == kTagOtherPass) {
        const StampInfo& si = ts_info_[slot][i];
        uint64_t key = (uint64_t(si.width) << 44) ^ (uint64_t(si.height) << 28) ^
                       (uint64_t(si.format) << 8) ^ (uint64_t(si.colors) << 4) ^ si.depth;
        PassAgg& a = pass_agg_[key];
        a.info = si;
        a.seconds += dt;
        a.draws += si.draws;
        ++a.count;
        if (a.last_frame_no != stats_.gpu_frames) {
          a.last_frame_no = stats_.gpu_frames;
          a.last_frame.clear();
        }
        if (a.last_frame.size() < 8) {
          a.last_frame.push_back(si);
          a.last_frame.back().ms = float(dt * 1000.0);
        }
      }
    }
    stats_.gpu_passes += ts_tag_[slot][i] == kTagScenePass || ts_tag_[slot][i] == kTagOtherPass;
  }
}

bool Renderer::BeginRendering(const PassState& pass) {
  cmd_ = CmdCache();
  const auto& dfn = vulkan_device_->functions();
  VkCommandBuffer cb = frame().cb;
  VkRenderingAttachmentInfo color[4] = {};
  for (uint32_t i = 0; i < 4; ++i) {
    color[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    color[i].imageView = VK_NULL_HANDLE;
    color[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color[i].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    color[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    if (RenderTarget* rt = pass.color[i]) {
      TransitionImage(cb, rt->image, VK_IMAGE_ASPECT_COLOR_BIT, rt->layout,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
      color[i].imageView = rt->view;
      rt->last_used_frame = frame_number_;
    }
  }
  VkRenderingAttachmentInfo depth = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  if (pass.depth) {
    TransitionImage(cb, pass.depth->image,
                    VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, pass.depth->layout,
                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    depth.imageView = pass.depth->view;
    pass.depth->last_used_frame = frame_number_;
  }
  VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
  uint32_t area_w = Scaled(pass.width), area_h = Scaled(pass.height);
  for (RenderTarget* rt : pass.color) {
    if (rt) {
      area_w = std::min(area_w, rt->width);
      area_h = std::min(area_h, rt->height);
    }
  }
  if (pass.depth) {
    area_w = std::min(area_w, pass.depth->width);
    area_h = std::min(area_h, pass.depth->height);
  }
  ri.renderArea = {{0, 0}, {area_w, area_h}};
  ri.layerCount = 1;
  ri.colorAttachmentCount = 4;
  ri.pColorAttachments = color;
  ri.pDepthAttachment = pass.depth ? &depth : nullptr;
  ri.pStencilAttachment = pass.depth ? &depth : nullptr;
  rec_.BeginRendering(cb, ri);
  rendering_ = true;
  current_pass_ = pass;
  if (tracing_) {
    std::string t;
    for (uint32_t i = 0; i < 4; ++i) {
      if (pass.color[i]) {
        t += fmt::format(" c{}=[base {} pitch {} fmt {} {}x{}]", i, pass.color[i]->edram_base,
                         pass.color[i]->pitch, pass.color[i]->guest_format, pass.color[i]->width,
                         pass.color[i]->height);
      }
    }
    if (pass.depth) {
      t += fmt::format(" depth=[base {} fmt {} {}x{}]", pass.depth->edram_base,
                       pass.depth->guest_format, pass.depth->width, pass.depth->height);
    }
    REXGPU_WARN("[carbon-gpu] trace: pass {}x{}{}", pass.width, pass.height, t);
  }
  ++stats_.passes;
  return true;
}

// ---------------------------------------------------------------------------
// Shaders and pipelines
// ---------------------------------------------------------------------------

Shader* Renderer::LoadShader(xenos::ShaderType type, const uint32_t* guest_be,
                             uint32_t dword_count) {
  uint64_t hash = HashBytes(guest_be, size_t(dword_count) * 4, uint64_t(type));
  auto it = shaders_.find(hash);
  if (it != shaders_.end()) {
    return it->second.get();
  }
  auto shader = std::make_unique<Shader>();
  shader->type = type;
  shader->hash = hash;
  shader->ucode.resize(dword_count);
  for (uint32_t i = 0; i < dword_count; ++i) {
    shader->ucode[i] = ByteSwap32(guest_be[i]);
  }
  shader->translated = TranslateShader(type, shader->ucode.data(), dword_count);
  shader->translated_ok = shader->translated.valid;
  if (!shader->translated_ok) {
    REXGPU_ERROR("[carbon-gpu] failed to translate {} shader {:016X}: {}",
                 type == xenos::ShaderType::kVertex ? "vertex" : "pixel", hash,
                 shader->translated.error);
  }
  Shader* raw = shader.get();
  shaders_.emplace(hash, std::move(shader));
  return raw;
}

VkShaderModule Renderer::CreateModuleFromGlsl(const std::string& glsl, bool vertex,
                                              const char* what) {
  const uint64_t module_key = ShaderCompiler::KeyFor(glsl);
  {
    std::lock_guard<std::mutex> lock(module_mutex_);
    auto it = modules_by_key_.find(module_key);
    if (it != modules_by_key_.end()) {
      return it->second;
    }
  }
  std::vector<uint32_t> spirv;
  std::string error;
  if (!compiler_->Compile(glsl, vertex, spirv, error)) {
    REXGPU_ERROR("[carbon-gpu] failed to compile {}: {}", what, error);
    static int dumped = 0;
    if (dumped < 8) {
      ++dumped;
      REXGPU_ERROR("[carbon-gpu] GLSL:\n{}", glsl);
    }
    return VK_NULL_HANDLE;
  }
  ++stats_.shaders_compiled;
  const auto& dfn = vulkan_device_->functions();
  VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  ci.codeSize = spirv.size() * 4;
  ci.pCode = spirv.data();
  VkShaderModule module = VK_NULL_HANDLE;
  dfn.vkCreateShaderModule(vk_device_, &ci, nullptr, &module);
  if (module) {
    std::lock_guard<std::mutex> lock(module_mutex_);
    modules_by_key_[module_key] = module;
    module_keys_[module] = module_key;
  }
  return module;
}

VkShaderModule Renderer::ModuleForKey(uint64_t key) {
  {
    std::lock_guard<std::mutex> lock(module_mutex_);
    auto it = modules_by_key_.find(key);
    if (it != modules_by_key_.end()) {
      return it->second;
    }
  }
  std::vector<uint32_t> spirv;
  if (!compiler_->LoadCached(key, spirv)) {
    return VK_NULL_HANDLE;
  }
  VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  ci.codeSize = spirv.size() * 4;
  ci.pCode = spirv.data();
  VkShaderModule module = VK_NULL_HANDLE;
  vulkan_device_->functions().vkCreateShaderModule(vk_device_, &ci, nullptr, &module);
  if (module) {
    std::lock_guard<std::mutex> lock(module_mutex_);
    modules_by_key_[key] = module;
    module_keys_[module] = key;
  }
  return module;
}

static_assert(sizeof(VkShaderModule) == sizeof(uint64_t), "module keys replace the handles");

void Renderer::RecordWarmPipeline(const PipelineKey& key) {
  PipelineKey record = key;
  {
    std::lock_guard<std::mutex> lock(module_mutex_);
    auto vs = module_keys_.find(key.vs);
    auto ps = module_keys_.find(key.ps);
    if (vs == module_keys_.end() || ps == module_keys_.end()) {
      return;
    }
    std::memcpy(&record.vs, &vs->second, sizeof(uint64_t));
    std::memcpy(&record.ps, &ps->second, sizeof(uint64_t));
  }
  uint64_t hash = HashBytes(&record, sizeof(record));
  std::lock_guard<std::mutex> lock(warm_mutex_);
  if (!warm_seen_.insert(hash).second) {
    return;
  }
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(&record);
  warm_records_.insert(warm_records_.end(), bytes, bytes + sizeof(record));
  warm_dirty_ = true;
  pipeline_cache_dirty_ = true;
}

void Renderer::SaveWarmList() {
  std::vector<uint8_t> records;
  {
    std::lock_guard<std::mutex> lock(warm_mutex_);
    if (!warm_dirty_ || warm_path_.empty()) {
      return;
    }
    warm_dirty_ = false;
    records = warm_records_;
  }
  uint32_t header[3] = {kWarmMagic, kWarmVersion, uint32_t(sizeof(PipelineKey))};
  std::filesystem::path temp = warm_path_;
  temp += ".tmp";
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(header), sizeof(header));
    out.write(reinterpret_cast<const char*>(records.data()), std::streamsize(records.size()));
    if (!out) {
      return;
    }
  }
  ReplaceFile(temp, warm_path_);
}

void Renderer::RunPipelineWarmup() {
  std::vector<uint8_t> records;
  {
    std::lock_guard<std::mutex> lock(warm_mutex_);
    records = warm_records_;
  }
  const size_t count = records.size() / sizeof(PipelineKey);
  uint32_t queued = 0, missing = 0;
  const double start = NowSeconds();
  for (size_t i = 0; i < count; ++i) {
    PipelineKey key;
    std::memcpy(&key, records.data() + i * sizeof(PipelineKey), sizeof(key));
    uint64_t vs_key, ps_key;
    std::memcpy(&vs_key, &key.vs, sizeof(uint64_t));
    std::memcpy(&ps_key, &key.ps, sizeof(uint64_t));
    VkShaderModule vs = ModuleForKey(vs_key);
    VkShaderModule ps = ModuleForKey(ps_key);
    if (!vs || !ps) {
      ++missing;
      continue;
    }
    key.vs = vs;
    key.ps = ps;
    uint64_t hash = HashBytes(&key, sizeof(key));
    VkPipelineLayout layout = GetPipelineLayout(key.vs_textures, key.ps_textures);
    std::lock_guard<std::mutex> lock(pipeline_mutex_);
    if (pipelines_.count(hash)) {
      continue;
    }
    if (pipeline_workers_.empty()) {
      pipelines_.emplace(hash, BuildPipeline(key, layout));
    } else {
      pipelines_.emplace(hash, VK_NULL_HANDLE);
      warm_remaining_.fetch_add(1, std::memory_order_relaxed);
      pipeline_jobs_.push_back({std::make_shared<PipelineKey>(key), layout, hash, true});
      pipeline_cv_.notify_one();
    }
    ++queued;
  }
  warm_started_ = start;
  warm_queued_ = queued;
  if (pipeline_workers_.empty() && queued) {
    REXGPU_INFO("[carbon-gpu] pipeline warm-up finished: {} pipelines in {:.1f} s", queued,
                NowSeconds() - start);
  }
  REXGPU_INFO("[carbon-gpu] pipeline warm-up: {} pipelines queued from earlier sessions "
              "({} without cached shaders), {:.0f} ms",
              queued, missing, (NowSeconds() - start) * 1000.0);
}

static void DumpGlsl(uint64_t hash, const char* suffix, const std::string& glsl) {
  if (g_glsl_dump_dir.empty()) {
    return;
  }
  char name[64];
  std::snprintf(name, sizeof(name), "%016llx_%s.glsl", static_cast<unsigned long long>(hash),
                suffix);
  std::ofstream(g_glsl_dump_dir / name) << glsl;
}

VkShaderModule Renderer::GetVertexShaderModule(Shader* vs, const VertexShaderVariant& variant) {
  for (const auto& m : vs->vs_modules) {
    if (m.variant == variant) {
      return m.module;
    }
  }
  std::string glsl = BuildVertexShaderGlsl(vs->translated, variant);
  DumpGlsl(vs->hash, variant.rect_list ? "vs_rect" : "vs", glsl);
  VkShaderModule module = CreateModuleFromGlsl(glsl, true, "vertex shader");
  vs->vs_modules.push_back({variant, module});
  return module;
}

VkShaderModule Renderer::GetPixelShaderModule(Shader* ps, const PixelShaderVariant& variant) {
  for (const auto& m : ps->ps_modules) {
    if (m.variant == variant) {
      return m.module;
    }
  }
  std::string glsl = BuildPixelShaderGlsl(ps->translated, variant);
  DumpGlsl(ps->hash, "ps", glsl);
  VkShaderModule module = CreateModuleFromGlsl(glsl, false, "pixel shader");
  ps->ps_modules.push_back({variant, module});
  return module;
}

VkDescriptorSetLayout Renderer::GetTextureSetLayout(uint32_t count) {
  if (count >= texture_set_layouts_.size()) {
    count = uint32_t(texture_set_layouts_.size() - 1);
  }
  VkDescriptorSetLayout& layout = texture_set_layouts_[count];
  if (layout) {
    return layout;
  }
  std::vector<VkDescriptorSetLayoutBinding> b(count);
  for (uint32_t i = 0; i < count; ++i) {
    b[i].binding = i;
    b[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    b[i].descriptorCount = 1;
    b[i].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  }
  VkDescriptorSetLayoutCreateInfo ci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  ci.bindingCount = count;
  ci.pBindings = b.data();
  vulkan_device_->functions().vkCreateDescriptorSetLayout(vk_device_, &ci, nullptr, &layout);
  return layout;
}

VkPipelineLayout Renderer::GetPipelineLayout(uint32_t vs_textures, uint32_t ps_textures) {
  uint32_t key = (vs_textures << 16) | ps_textures;
  auto it = pipeline_layouts_.find(key);
  if (it != pipeline_layouts_.end()) {
    return it->second;
  }
  VkDescriptorSetLayout sets[3] = {set0_layout_, GetTextureSetLayout(vs_textures),
                                   GetTextureSetLayout(ps_textures)};
  VkPipelineLayoutCreateInfo ci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  ci.setLayoutCount = 3;
  ci.pSetLayouts = sets;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  vulkan_device_->functions().vkCreatePipelineLayout(vk_device_, &ci, nullptr, &layout);
  pipeline_layouts_.emplace(key, layout);
  return layout;
}

VkPipeline Renderer::GetPipeline(const PipelineKey& key) {
  // Hashed as raw bytes: no padding allowed.
  static_assert(std::has_unique_object_representations_v<PipelineKey>);
  uint64_t hash = HashBytes(&key, sizeof(key));
  {
    std::lock_guard<std::mutex> lock(pipeline_mutex_);
    auto it = pipelines_.find(hash);
    if (it != pipelines_.end()) {
      return it->second;  // VK_NULL_HANDLE while a worker is still building it
    }
    if (!pipeline_workers_.empty()) {
      RecordWarmPipeline(key);
      // Built off the command thread: the draws that need it are skipped for
      // the few frames it takes, instead of the whole frame stalling.
      // At the front: a draw on screen waits for it, ahead of the warm-up's list (a shader pack can
      // queue many hundreds at the first start).
      pipelines_.emplace(hash, VK_NULL_HANDLE);
      pipeline_jobs_.push_front({std::make_shared<PipelineKey>(key),
                                 GetPipelineLayout(key.vs_textures, key.ps_textures), hash});
      pipeline_cv_.notify_one();
      ++stats_.pipelines_created;
      return VK_NULL_HANDLE;
    }
  }
  RecordWarmPipeline(key);
  VkPipeline pipeline =
      BuildPipeline(key, GetPipelineLayout(key.vs_textures, key.ps_textures));
  ++stats_.pipelines_created;
  frame_pipeline_builds_++;
  {
    std::lock_guard<std::mutex> lock(pipeline_mutex_);
    pipelines_.emplace(hash, pipeline);
  }
  pipeline_cache_dirty_ = true;
  return pipeline;
}

void Renderer::PipelineWorker() {
  for (;;) {
    PipelineJob job;
    {
      std::unique_lock<std::mutex> lock(pipeline_mutex_);
      pipeline_cv_.wait(lock, [this] { return pipeline_stop_ || !pipeline_jobs_.empty(); });
      if (pipeline_stop_) {
        return;
      }
      job = pipeline_jobs_.front();
      pipeline_jobs_.pop_front();
    }
    VkPipeline pipeline = BuildPipeline(*job.key, job.layout);
    if (job.warm && warm_remaining_.fetch_sub(1, std::memory_order_acq_rel) == 1) {
      REXGPU_INFO("[carbon-gpu] pipeline warm-up finished: {} pipelines in {:.1f} s",
                  warm_queued_.load(), NowSeconds() - warm_started_.load());
    }
    bool idle;
    {
      std::lock_guard<std::mutex> lock(pipeline_mutex_);
      pipelines_[job.hash] = pipeline;
      idle = pipeline_jobs_.empty();
    }
    pipeline_cache_dirty_ = true;
    if (idle) {
      SavePipelineCacheIfDue(3.0);
    }
  }
}

void Renderer::SavePipelineCacheIfDue(double min_interval) {
  if (!pipeline_cache_dirty_) {
    return;
  }
  std::lock_guard<std::mutex> lock(pipeline_cache_save_mutex_);
  double now = NowSeconds();
  if (now - pipeline_cache_saved_at_ < min_interval) {
    return;
  }
  pipeline_cache_dirty_ = false;
  pipeline_cache_saved_at_ = now;
  SavePipelineCache();
  SaveWarmList();
}

VkPipeline Renderer::BuildPipeline(const PipelineKey& key, VkPipelineLayout layout) {
  const auto& dfn = vulkan_device_->functions();
  VkPipelineShaderStageCreateInfo stages[2] = {};
  stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = key.vs;
  stages[0].pName = "main";
  stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = key.ps;
  stages[1].pName = "main";

  VkPipelineVertexInputStateCreateInfo vi = {
      VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo ia = {
      VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  ia.topology = VkPrimitiveTopology(key.topology);
  ia.primitiveRestartEnable = key.primitive_restart;
  VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  vp.viewportCount = 1;
  vp.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo rs = {
      VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  rs.depthClampEnable = key.depth_clamp ? VK_TRUE : VK_FALSE;
  rs.polygonMode = VkPolygonMode(key.polygon_mode);
  rs.cullMode = key.cull_mode;
  rs.frontFace = VkFrontFace(key.front_face);
  rs.depthBiasEnable = key.depth_bias;
  rs.lineWidth = 1.0f;
  VkPipelineMultisampleStateCreateInfo ms = {
      VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  ms.alphaToCoverageEnable = key.alpha_to_coverage;
  VkPipelineDepthStencilStateCreateInfo ds = {
      VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  ds.depthTestEnable = key.depth_test;
  ds.depthWriteEnable = key.depth_write;
  ds.depthCompareOp = VkCompareOp(key.depth_compare);
  ds.stencilTestEnable = key.stencil_test;
  auto stencil = [](const uint32_t* s) {
    VkStencilOpState o = {};
    o.failOp = VkStencilOp(s[0]);
    o.passOp = VkStencilOp(s[1]);
    o.depthFailOp = VkStencilOp(s[2]);
    o.compareOp = VkCompareOp(s[3]);
    o.compareMask = 0xFF;
    o.writeMask = 0xFF;
    return o;
  };
  ds.front = stencil(key.stencil_front);
  ds.back = stencil(key.stencil_back);
  VkPipelineColorBlendAttachmentState att[4] = {};
  for (uint32_t i = 0; i < 4; ++i) {
    att[i].blendEnable = key.blend[i][0];
    att[i].srcColorBlendFactor = VkBlendFactor(key.blend[i][1]);
    att[i].dstColorBlendFactor = VkBlendFactor(key.blend[i][2]);
    att[i].colorBlendOp = VkBlendOp(key.blend[i][3]);
    att[i].srcAlphaBlendFactor = VkBlendFactor(key.blend[i][4]);
    att[i].dstAlphaBlendFactor = VkBlendFactor(key.blend[i][5]);
    att[i].alphaBlendOp = VkBlendOp(key.blend[i][6]);
    att[i].colorWriteMask = key.write_mask[i];
  }
  VkPipelineColorBlendStateCreateInfo cb = {
      VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  cb.attachmentCount = 4;
  cb.pAttachments = att;
  VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT,           VK_DYNAMIC_STATE_SCISSOR,
                          VK_DYNAMIC_STATE_DEPTH_BIAS,         VK_DYNAMIC_STATE_BLEND_CONSTANTS,
                          VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK, VK_DYNAMIC_STATE_STENCIL_WRITE_MASK,
                          VK_DYNAMIC_STATE_STENCIL_REFERENCE};
  VkPipelineDynamicStateCreateInfo dy = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dy.dynamicStateCount = uint32_t(std::size(dyn));
  dy.pDynamicStates = dyn;
  VkFormat color_formats[4];
  for (uint32_t i = 0; i < 4; ++i) color_formats[i] = VkFormat(key.color_formats[i]);
  VkPipelineRenderingCreateInfo rendering = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
  rendering.colorAttachmentCount = 4;
  rendering.pColorAttachmentFormats = color_formats;
  rendering.depthAttachmentFormat = VkFormat(key.depth_format);
  rendering.stencilAttachmentFormat = VkFormat(key.depth_format);

  VkGraphicsPipelineCreateInfo ci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  ci.pNext = &rendering;
  ci.stageCount = 2;
  ci.pStages = stages;
  ci.pVertexInputState = &vi;
  ci.pInputAssemblyState = &ia;
  ci.pViewportState = &vp;
  ci.pRasterizationState = &rs;
  ci.pMultisampleState = &ms;
  ci.pDepthStencilState = &ds;
  ci.pColorBlendState = &cb;
  ci.pDynamicState = &dy;
  ci.layout = layout;
  VkPipeline pipeline = VK_NULL_HANDLE;
  VkResult r = dfn.vkCreateGraphicsPipelines(vk_device_, pipeline_cache_, 1, &ci, nullptr, &pipeline);
  if (r != VK_SUCCESS) {
    REXGPU_ERROR("[carbon-gpu] vkCreateGraphicsPipelines failed: {}", int(r));
    return VK_NULL_HANDLE;
  }
  return pipeline;
}

// ---------------------------------------------------------------------------
// Draws
// ---------------------------------------------------------------------------

namespace {

VkCompareOp ToVkCompare(xenos::CompareFunction f) {
  // Xenos and Vulkan share the same encoding.
  return VkCompareOp(uint32_t(f));
}

VkStencilOp ToVkStencilOp(xenos::StencilOp op) {
  switch (op) {
    case xenos::StencilOp::kKeep: return VK_STENCIL_OP_KEEP;
    case xenos::StencilOp::kZero: return VK_STENCIL_OP_ZERO;
    case xenos::StencilOp::kReplace: return VK_STENCIL_OP_REPLACE;
    case xenos::StencilOp::kIncrementClamp: return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
    case xenos::StencilOp::kDecrementClamp: return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
    case xenos::StencilOp::kInvert: return VK_STENCIL_OP_INVERT;
    case xenos::StencilOp::kIncrementWrap: return VK_STENCIL_OP_INCREMENT_AND_WRAP;
    case xenos::StencilOp::kDecrementWrap: return VK_STENCIL_OP_DECREMENT_AND_WRAP;
  }
  return VK_STENCIL_OP_KEEP;
}

VkBlendFactor ToVkBlendFactor(xenos::BlendFactor f) {
  switch (f) {
    case xenos::BlendFactor::kZero: return VK_BLEND_FACTOR_ZERO;
    case xenos::BlendFactor::kOne: return VK_BLEND_FACTOR_ONE;
    case xenos::BlendFactor::kSrcColor: return VK_BLEND_FACTOR_SRC_COLOR;
    case xenos::BlendFactor::kOneMinusSrcColor: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case xenos::BlendFactor::kSrcAlpha: return VK_BLEND_FACTOR_SRC_ALPHA;
    case xenos::BlendFactor::kOneMinusSrcAlpha: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case xenos::BlendFactor::kDstColor: return VK_BLEND_FACTOR_DST_COLOR;
    case xenos::BlendFactor::kOneMinusDstColor: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case xenos::BlendFactor::kDstAlpha: return VK_BLEND_FACTOR_DST_ALPHA;
    case xenos::BlendFactor::kOneMinusDstAlpha: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case xenos::BlendFactor::kConstantColor: return VK_BLEND_FACTOR_CONSTANT_COLOR;
    case xenos::BlendFactor::kOneMinusConstantColor:
      return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
    case xenos::BlendFactor::kConstantAlpha: return VK_BLEND_FACTOR_CONSTANT_ALPHA;
    case xenos::BlendFactor::kOneMinusConstantAlpha:
      return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
    case xenos::BlendFactor::kSrcAlphaSaturate: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
  }
  return VK_BLEND_FACTOR_ONE;
}

VkBlendOp ToVkBlendOp(xenos::BlendOp op) {
  switch (op) {
    case xenos::BlendOp::kAdd: return VK_BLEND_OP_ADD;
    case xenos::BlendOp::kSubtract: return VK_BLEND_OP_SUBTRACT;
    case xenos::BlendOp::kMin: return VK_BLEND_OP_MIN;
    case xenos::BlendOp::kMax: return VK_BLEND_OP_MAX;
    case xenos::BlendOp::kRevSubtract: return VK_BLEND_OP_REVERSE_SUBTRACT;
  }
  return VK_BLEND_OP_ADD;
}

constexpr uint32_t kColorInfoRegs[4] = {0x2001, 0x2003, 0x2004, 0x2005};
constexpr uint32_t kBlendControlRegs[4] = {0x2201, 0x2209, 0x220A, 0x220B};

}  // namespace

void Renderer::ComputeViewport(const RegisterFile& regs, uint32_t rt_width, uint32_t rt_height,
                               DrawConstants& c, VkViewport& viewport, VkRect2D& scissor) {
  using namespace rex::graphics;
  auto vte = regs.Get<reg::PA_CL_VTE_CNTL>();
  auto mode = regs.Get<reg::PA_SU_SC_MODE_CNTL>();
  auto vtx_cntl = regs.Get<reg::PA_SU_VTX_CNTL>();
  float sx = vte.vport_x_scale_ena ? regs.GetFloat(XE_GPU_REG_PA_CL_VPORT_XSCALE) : 1.0f;
  float ox = vte.vport_x_offset_ena ? regs.GetFloat(XE_GPU_REG_PA_CL_VPORT_XOFFSET) : 0.0f;
  float sy = vte.vport_y_scale_ena ? regs.GetFloat(XE_GPU_REG_PA_CL_VPORT_YSCALE) : 1.0f;
  float oy = vte.vport_y_offset_ena ? regs.GetFloat(XE_GPU_REG_PA_CL_VPORT_YOFFSET) : 0.0f;
  float sz = vte.vport_z_scale_ena ? regs.GetFloat(XE_GPU_REG_PA_CL_VPORT_ZSCALE) : 1.0f;
  float oz = vte.vport_z_offset_ena ? regs.GetFloat(XE_GPU_REG_PA_CL_VPORT_ZOFFSET) : 0.0f;
  float win_x = 0.0f, win_y = 0.0f;
  auto window_offset = regs.Get<reg::PA_SC_WINDOW_OFFSET>();
  if (mode.vtx_window_offset_enable) {
    win_x = float(window_offset.window_x_offset);
    win_y = float(window_offset.window_y_offset);
  }
  // Direct3D pixel centers are at integer coordinates.
  float half = vtx_cntl.pix_center == xenos::PixelCenter::kD3DZero ? 0.5f : 0.0f;
  float w = float(std::max<uint32_t>(rt_width, 1));
  float h = float(std::max<uint32_t>(rt_height, 1));
  c.ndc_scale[0] = sx * 2.0f / w;
  c.ndc_scale[1] = sy * 2.0f / h;
  c.ndc_scale[2] = sz;
  c.ndc_offset[0] = (ox + win_x + half) * 2.0f / w - 1.0f;
  c.ndc_offset[1] = (oy + win_y + half) * 2.0f / h - 1.0f;
  c.ndc_offset[2] = oz;
  c.vtx[0] = (vte.vtx_xy_fmt ? 1u : 0u) | (vte.vtx_z_fmt ? 2u : 0u) | (vte.vtx_w0_fmt ? 4u : 0u);
  c.pixel_pos[0] = 1.0f;
  c.pixel_pos[1] = 1.0f;
  // Param gen position: host pixel centers are at +0.5.
  c.pixel_pos[2] = -win_x - 0.5f + (half > 0.0f ? 0.0f : 0.5f);
  c.pixel_pos[3] = -win_y - 0.5f + (half > 0.0f ? 0.0f : 0.5f);

  viewport = {0.0f, 0.0f, w, h, 0.0f, 1.0f};

  // Scissor: window scissor (with the window offset) intersected with the
  // screen scissor and the render target.
  auto wtl = regs.Get<reg::PA_SC_WINDOW_SCISSOR_TL>();
  auto wbr = regs.Get<reg::PA_SC_WINDOW_SCISSOR_BR>();
  auto stl = regs.Get<reg::PA_SC_SCREEN_SCISSOR_TL>();
  auto sbr = regs.Get<reg::PA_SC_SCREEN_SCISSOR_BR>();
  int32_t x0 = int32_t(wtl.tl_x), y0 = int32_t(wtl.tl_y);
  int32_t x1 = int32_t(wbr.br_x), y1 = int32_t(wbr.br_y);
  if (!wtl.window_offset_disable) {
    x0 += window_offset.window_x_offset;
    x1 += window_offset.window_x_offset;
    y0 += window_offset.window_y_offset;
    y1 += window_offset.window_y_offset;
  }
  x0 = std::max(x0, int32_t(stl.tl_x));
  y0 = std::max(y0, int32_t(stl.tl_y));
  x1 = std::min(x1, int32_t(sbr.br_x));
  y1 = std::min(y1, int32_t(sbr.br_y));
  x0 = std::clamp(x0, 0, int32_t(rt_width));
  y0 = std::clamp(y0, 0, int32_t(rt_height));
  x1 = std::clamp(x1, x0, int32_t(rt_width));
  y1 = std::clamp(y1, y0, int32_t(rt_height));
  if (res_scale_ != 1.0f) {
    // Guest pixels to host pixels; the NDC transform above is scale-free.
    const float s = res_scale_;
    // Whole host pixels. With w * s fractional (a 256-row tile at 67 %: 171.52), the driver clips
    // fragments at the truncated viewport edge (NVK: 171), so the last row inside the scissor was
    // never drawn: the frontend renders its 3D scene in 1280x256 tiles and that row showed as a
    // black line across the career menu at row 171 (480p) or 212 (600p). The NDC transform is
    // rebuilt for the guest extent this viewport covers, so host = guest * s still holds exactly.
    const float vw = std::ceil(w * s), vh = std::ceil(h * s);
    const float ew = vw / s, eh = vh / s;
    c.ndc_scale[0] = sx * 2.0f / ew;
    c.ndc_scale[1] = sy * 2.0f / eh;
    c.ndc_offset[0] = (ox + win_x + half) * 2.0f / ew - 1.0f;
    c.ndc_offset[1] = (oy + win_y + half) * 2.0f / eh - 1.0f;
    viewport = {0.0f, 0.0f, vw, vh, 0.0f, 1.0f};
    int32_t max_x = int32_t(Scaled(rt_width)), max_y = int32_t(Scaled(rt_height));
    int32_t hx0 = std::min(int32_t(std::floor(x0 * s)), max_x);
    int32_t hy0 = std::min(int32_t(std::floor(y0 * s)), max_y);
    int32_t hx1 = std::clamp(int32_t(std::ceil(x1 * s)), hx0, max_x);
    int32_t hy1 = std::clamp(int32_t(std::ceil(y1 * s)), hy0, max_y);
    if (x1 == x0) hx1 = hx0;
    if (y1 == y0) hy1 = hy0;
    scissor = {{hx0, hy0}, {uint32_t(hx1 - hx0), uint32_t(hy1 - hy0)}};
    // Param gen positions stay in guest pixels.
    c.pixel_pos[0] = 1.0f / s;
    c.pixel_pos[1] = 1.0f / s;
    return;
  }
  scissor = {{x0, y0}, {uint32_t(x1 - x0), uint32_t(y1 - y0)}};
}

namespace {
constexpr uint32_t kArenaPageBytes = 16 * 1024;
// How many frames an unchanged vertex page may go between checks (it doubles up to this). A buffer the
// game rewrites between two checks is drawn from the old copy until the next one: a suspect for the
// random one-frame white flash (a stray giant polygon). 1 = every page checked every frame it is used.
// Default 1: with 4 the car shadow (rewritten by the game each frame) slid behind the car at low fps,
// and checking every frame cost no measurable fps.
uint8_t g_arena_max_interval = 1;
// Sparse check (carbon_gpu_vertex_sparse_check): XXH3 over a whole 16 KiB page every frame was the
// largest single cost of the renderer thread in Race Wars starts (10-12 % of its samples, with the
// texture checks). A rewrite of a vertex buffer changes its positions everywhere, so one 64-byte
// line in eight finds it the same frame; a partial one is found by the full check within 8 frames.
constexpr uint64_t kArenaFullCheckFrames = 8;
uint64_t SparseHash(const uint8_t* p, uint32_t n) {
  uint64_t h = 0x9E3779B97F4A7C15ull ^ n;
  for (uint32_t at = 0; at + 64 <= n; at += 512) {
    uint64_t w[8];
    std::memcpy(w, p + at, 64);
    for (uint64_t v : w) {
      h ^= v;
      h *= 0xFF51AFD7ED558CCDull;
      h ^= h >> 32;
    }
  }
  return h | 1;
}
}  // namespace

bool Renderer::CreateVertexArena() {
  int32_t mb = REXCVAR_GET(carbon_gpu_vertex_arena_mb);
  g_arena_max_interval = uint8_t(std::clamp(REXCVAR_GET(carbon_gpu_vertex_arena_check_interval), 1, 8));
  REXGPU_INFO("[carbon-gpu] vertex arena: {} MiB, unchanged pages checked at least every {} frames", mb,
              uint32_t(g_arena_max_interval));
  if (mb <= 0) {
    return true;
  }
  const auto& props = vulkan_device_->properties();
  arena_size_ = std::min<VkDeviceSize>(VkDeviceSize(mb) << 20, props.maxStorageBufferRange);
  arena_size_ = std::min<VkDeviceSize>(arena_size_, 0x7FFFFFF0u);
  VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  bci.size = arena_size_;
  bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
  VmaAllocationCreateInfo aci = {};
  aci.usage = VMA_MEMORY_USAGE_AUTO;
  aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
              VMA_ALLOCATION_CREATE_MAPPED_BIT;
  VmaAllocationInfo info = {};
  if (vmaCreateBuffer(allocator_, &bci, &aci, &arena_buffer_, &arena_allocation_, &info) !=
      VK_SUCCESS) {
    REXGPU_WARN("[carbon-gpu] could not allocate the {} MiB vertex arena; uploading per frame", mb);
    arena_buffer_ = VK_NULL_HANDLE;
    arena_size_ = 0;
    return true;
  }
  arena_mapped_ = static_cast<uint8_t*>(info.pMappedData);
  return true;
}

uint32_t Renderer::ArenaLookup(uint64_t key) const {
  if (arena_slot_state_.empty()) {
    return UINT32_MAX;
  }
  const size_t mask = arena_slot_state_.size() - 1;
  for (size_t i = ArenaSlotHash(key) & mask;; i = (i + 1) & mask) {
    const uint8_t state = arena_slot_state_[i];
    if (state == 0) return UINT32_MAX;
    if (state == 2 && arena_slot_key_[i] == key) return arena_slot_entry_[i];
  }
}

void Renderer::ArenaInsert(uint64_t key, uint32_t entry) {
  // Keep at most half the slots in use (erased ones count), growing or cleaning out erased slots.
  if ((arena_slots_used_ + 1) * 2 > arena_slot_state_.size()) {
    size_t capacity = std::max<size_t>(arena_slot_state_.size(), size_t(1) << 16);
    while ((arena_live_ + 1) * 2 > capacity) capacity *= 2;
    std::vector<uint64_t> old_keys(capacity, 0);
    std::vector<uint32_t> old_entries(capacity, 0);
    std::vector<uint8_t> old_states(capacity, 0);
    old_keys.swap(arena_slot_key_);
    old_entries.swap(arena_slot_entry_);
    old_states.swap(arena_slot_state_);
    arena_slots_used_ = 0;
    const size_t mask = capacity - 1;
    for (size_t j = 0; j < old_states.size(); ++j) {
      if (old_states[j] != 2) continue;
      size_t i = ArenaSlotHash(old_keys[j]) & mask;
      while (arena_slot_state_[i]) i = (i + 1) & mask;
      arena_slot_key_[i] = old_keys[j];
      arena_slot_entry_[i] = old_entries[j];
      arena_slot_state_[i] = 2;
      ++arena_slots_used_;
    }
  }
  const size_t mask = arena_slot_state_.size() - 1;
  size_t i = ArenaSlotHash(key) & mask;
  while (arena_slot_state_[i] == 2) i = (i + 1) & mask;
  if (arena_slot_state_[i] == 0) ++arena_slots_used_;
  arena_slot_key_[i] = key;
  arena_slot_entry_[i] = entry;
  arena_slot_state_[i] = 2;
  ++arena_live_;
}

void Renderer::ArenaErase(uint64_t key) {
  if (arena_slot_state_.empty()) {
    return;
  }
  const size_t mask = arena_slot_state_.size() - 1;
  for (size_t i = ArenaSlotHash(key) & mask;; i = (i + 1) & mask) {
    const uint8_t state = arena_slot_state_[i];
    if (state == 0) return;
    if (state == 2 && arena_slot_key_[i] == key) {
      arena_slot_state_[i] = 1;  // erased: lookups keep probing past it
      --arena_live_;
      return;
    }
  }
}

void Renderer::ArenaClear() {
  // clear() keeps the capacity: nothing is freed, the next fill reuses the memory.
  arena_entry_list_.clear();
  arena_pages_.clear();
  std::fill(arena_slot_state_.begin(), arena_slot_state_.end(), uint8_t(0));
  arena_slots_used_ = 0;
  arena_live_ = 0;
}

// Makes [lo, hi) bytes of the guest vertex buffer available in the arena.
// Returns false when the buffer has to go through the per-frame upload.
bool Renderer::ArenaFetch(uint64_t key, uint32_t address, uint32_t size, uint32_t lo, uint32_t hi,
                          uint32_t& dword_offset) {
  if (!arena_buffer_ || !size || size > arena_size_ / 4) {
    return false;
  }
  const uint8_t* src = physical_base_ + (address & 0x1FFFFFFF);
  const bool sparse_check = REXCVAR_GET(carbon_gpu_vertex_sparse_check);
  for (int attempt = 0; attempt < 2; ++attempt) {
    uint32_t index = ArenaLookup(key);
    if (index == UINT32_MAX) {
      auto ch = arena_changes_.find(key);
      if (ch != arena_changes_.end() && ch->second >= 3) {
        return false;  // rewritten too often to be worth caching
      }
      VkDeviceSize aligned = AlignUp64(size, 256);
      if (arena_used_ + aligned > arena_size_) {
        arena_reset_pending_ = true;
        return false;
      }
      ArenaEntry e;
      e.key = key;
      e.offset = uint32_t(arena_used_);
      e.size = size;
      e.pages = (size + kArenaPageBytes - 1) / kArenaPageBytes;
      e.dynamic = ch != arena_changes_.end() && ch->second > 0;
      e.first_page = uint32_t(arena_pages_.size());
      arena_pages_.resize(arena_pages_.size() + e.pages);
      arena_used_ += aligned;
      index = uint32_t(arena_entry_list_.size());
      arena_entry_list_.push_back(e);
      ArenaInsert(key, index);
    }
    const ArenaEntry e = arena_entry_list_[index];
    ArenaPage* pages = arena_pages_.data() + e.first_page;
    bool changed = false;
    if (hi > lo) {
      uint32_t first = lo / kArenaPageBytes, last = (hi - 1) / kArenaPageBytes;
      for (uint32_t p = first; p <= last && p < e.pages; ++p) {
        ArenaPage& page = pages[p];
        if (!e.dynamic || !page.hash) {
          if (page.checked == frame_number_) continue;
          if (page.hash && frame_number_ < page.checked + page.interval) continue;
        }
        uint32_t page_start = p * kArenaPageBytes;
        uint32_t n = std::min(kArenaPageBytes, size - page_start);
        const uint8_t* page_src = src + page_start;
        if (page.hash && !e.dynamic && sparse_check &&
            frame_number_ - page.full_checked < kArenaFullCheckFrames) {
          stats_.hash_bytes[1] += n / 8;
          if (SparseHash(page_src, n) != page.sparse) {
            changed = true;
            break;
          }
          page.checked = frame_number_;
          continue;
        }
        stats_.hash_bytes[e.dynamic ? 2 : 0] += n;
        uint64_t h = HashBytes(page_src, n, 0) | 1;
        if (!page.hash) {
          std::memcpy(arena_mapped_ + e.offset + page_start, page_src, n);
          vmaFlushAllocation(allocator_, arena_allocation_, e.offset + page_start, n);
          page.hash = h;
          page.sparse = SparseHash(page_src, n);
          page.full_checked = frame_number_;
          stats_.arena_bytes += n;
        } else if (h != page.hash) {
          changed = true;
          break;
        } else {
          page.full_checked = frame_number_;
          page.interval = std::min<uint8_t>(page.interval * 2, g_arena_max_interval);
        }
        page.checked = frame_number_;
      }
    }
    if (!changed) {
      dword_offset = e.offset / 4;
      return true;
    }
    // The buffer was rewritten. Frames in flight may still read the old copy, so
    // never overwrite it: drop the entry and copy into a fresh one (or give up on
    // buffers that keep changing).
    uint8_t& count = arena_changes_[key];
    if (count < 255) ++count;
    ArenaErase(key);
    if (count >= 3) {
      return false;
    }
  }
  return false;
}

bool Renderer::SetupVertexData(const RegisterFile& regs, Shader* vs, DrawConstants& c,
                               const VertexRange& range) {
  const TranslatedShader& t = vs->translated;
  const bool use_ranges = REXCVAR_GET(carbon_gpu_vertex_ranges);
  const bool upload_ranges = use_ranges && REXCVAR_GET(carbon_gpu_vertex_upload_ranges);
  std::memset(c.vfetch, 0, sizeof(c.vfetch));
  if (vertex_upload_slots_.empty()) {
    vertex_upload_slots_.resize(kVertexUploadSlots);
  }
  // Only the fetch constants the shader uses (the others stay 0).
  for (uint32_t word = 0; word < 3; ++word) {
    for (uint32_t bits = t.vfetch_used[word]; bits; bits &= bits - 1) {
      const uint32_t i = word * 32 + uint32_t(__builtin_ctz(bits));
      xenos::xe_gpu_vertex_fetch_t fetch = regs.GetVertexFetch(i);
      uint32_t address = fetch.address << 2;
      uint32_t size = fetch.size << 2;
      if (fetch.type != xenos::FetchConstantType::kVertex || !size) {
        // Point at a zeroed dword so reads are defined.
        size = 0;
      }
      size = std::min<uint32_t>(size, uint32_t(chunk_size_ / 4));
      uint64_t key = (uint64_t(address) << 32) | size;

      uint32_t lo = 0, hi = size;
      bool ranged = false;
      if (size) {
        uint32_t stride = t.vfetch_stride[i];
        if (use_ranges && range.known && stride && !(t.vfetch_computed[i >> 5] & (1u << (i & 31)))) {
          uint64_t lo64 = uint64_t(range.min_index) * stride * 4;
          uint64_t hi64 = (uint64_t(range.max_index) * stride +
                           std::max<uint32_t>(stride, t.vfetch_extent[i])) * 4;
          lo = uint32_t(std::min<uint64_t>(lo64, size));
          hi = uint32_t(std::min<uint64_t>(hi64, size));
          ranged = true;
        }
        uint32_t arena_dwords;
        if (ArenaFetch(key, address, size, lo, hi, arena_dwords)) {
          c.vfetch[i * 2] = arena_dwords;
          c.vfetch[i * 2 + 1] = uint32_t(fetch.endian) | 0x80000000u;
          ++stats_.arena_draws;
          continue;
        }
      }
      ++stats_.chunk_vertex_draws;
      if (vertex_upload_cache_chunk_ != current_chunk_) {
        ++vertex_upload_stamp_;
        vertex_upload_cache_chunk_ = current_chunk_;
      }
      // The whole buffer unless the draw's index range is known (then only the bytes it reaches).
      if (!(upload_ranges && ranged) || hi <= lo) {
        lo = 0;
        hi = size;
      }
      const uint32_t len = hi - lo;
      const uint8_t* vsrc = physical_base_ + (address & 0x1FFFFFFF);
      // Small ranges only: big ones keep the plain per-chunk reuse (hashing them per draw costs too much).
      const uint64_t vhash = (len && len <= 64 * 1024) ? HashBytes(vsrc + lo, len, 0) : 0;
      if (len && len <= 64 * 1024) stats_.hash_bytes[3] += len;

      const uint64_t mix = key ^ (uint64_t(lo) * 0x9E3779B97F4A7C15ull) ^ (uint64_t(hi) << 17);
      const size_t mask = kVertexUploadSlots - 1;
      size_t start = size_t((mix ^ (mix >> 29)) * 0xBF58476D1CE4E5B9ull >> 40) & mask;
      VertexUploadSlot* found = nullptr;
      VertexUploadSlot* free_slot = nullptr;
      for (size_t probe = 0; probe < kVertexUploadProbes; ++probe) {
        VertexUploadSlot& slot = vertex_upload_slots_[(start + probe) & mask];
        if (slot.stamp != vertex_upload_stamp_) {
          if (!free_slot) free_slot = &slot;
          break;
        }
        if (slot.key == key && slot.lo == lo && slot.hi == hi) {
          found = &slot;
          break;
        }
      }
      uint32_t dword_offset;
      if (found && found->hash == vhash) {
        dword_offset = found->dword_offset;
      } else {
        UploadAllocation a = Upload(std::max<uint32_t>(len, 16), 16);
        if (a.chunk != vertex_upload_cache_chunk_) {
          // A new chunk was started: the set 0 of this draw must use it, and
          // anything uploaded before is in the old chunk. Callers reserve
          // enough space up front, so this is rare; redo the whole draw setup.
          ++vertex_upload_stamp_;
          vertex_upload_cache_chunk_ = a.chunk;
          return false;
        }
        if (a.offset < lo) {
          // The shader adds the index offset to this base: it cannot start before the chunk.
          // Only at the very start of a chunk; copy the whole buffer instead.
          a = Upload(std::max<uint32_t>(size, 16), 16);
          if (a.chunk != vertex_upload_cache_chunk_) {
            ++vertex_upload_stamp_;
            vertex_upload_cache_chunk_ = a.chunk;
            return false;
          }
          std::memcpy(a.ptr, vsrc, size);
          c.vfetch[i * 2] = uint32_t(a.offset / 4);
          c.vfetch[i * 2 + 1] = uint32_t(fetch.endian);
          continue;
        }
        if (len) {
          std::memcpy(a.ptr, vsrc + lo, len);
        } else {
          std::memset(a.ptr, 0, 16);
        }
        dword_offset = uint32_t((a.offset - lo) / 4);
        VertexUploadSlot* slot = found ? found : free_slot ? free_slot : &vertex_upload_slots_[start];
        slot->key = key;
        slot->lo = lo;
        slot->hi = hi;
        slot->hash = vhash;
        slot->stamp = vertex_upload_stamp_;
        slot->dword_offset = dword_offset;
      }
      c.vfetch[i * 2] = dword_offset;
      c.vfetch[i * 2 + 1] = uint32_t(fetch.endian);
    }
  }
  return true;
}

// carbon_gpu_headlight_guard. In races the game moves the second headlight (another car's) to a
// different car for one or two frames about every 3 s and back (light_watch.bin of Dec 18: 13,
// then 5 and 21 such jumps, 30-450 m; a car moves less than 6 m per frame even at 15 fps). Those
// frames light the road and walls around the player: the "white flash".
//
// Decided once per frame: a jump of more than 25 m from the last accepted position is held, and
// the frame draws with the accepted direction, position and up, until the headlight has stayed
// at the new place for kSettleFrames frames in a row (a real change of car, taken that late).
//
// The world's headlight pass (ps 2B523F819FA65EDE) has them in c1/c3/c5, but holding only that
// shader left the flash in place (Dec 18 13:15): other shaders light with the same values. So
// every shader is compared, in its first 8 frames whose values are usable (in a race: menus and
// the garage have none, so a car shader first seen there is not given up on), with the exact
// values of the frame (pixel and vertex constants); the slots that match are where it keeps the second headlight, and those
// get the accepted values in held frames. A shader drawn before the headlight pass in a frame
// is compared once that frame's values are known (its constants are kept until then); once a
// shader with known slots is drawn, the frame's decision is taken right there, so earlier draws
// are held too.
void Renderer::ReadUploadSlots(const RegisterFile& regs, const Shader* s, uint32_t stage,
                               float (*out)[4], uint32_t max_slots, uint32_t* count) {
  const auto& t = s->translated;
  const bool packed = t.float_constants_compact && !t.float_constant_map.empty();
  uint32_t n = packed ? uint32_t(t.float_constant_map.size()) : t.float_constant_count;
  n = std::min(n, max_slots);
  for (uint32_t c = 0; c < n; ++c) {
    const uint32_t reg = packed ? t.float_constant_map[c] : c;
    std::memcpy(out[c], &regs.values[kRegFloatConstants + stage * 1024 + reg * 4], 16);
  }
  *count = n;
}

void Renderer::HeadlightDecide(const float cur[3][4]) {
  auto& g = headlight_guard_;
  g.decided = true;
  std::memcpy(g.cur, cur, sizeof(g.cur));
  auto dist = [](const float* a, const float* b) {
    const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
  };
  constexpr float kJump = 25.0f;
  constexpr uint32_t kSettleFrames = 6;
  if (g.have && frame_number_ == g.kept_frame + 1 && dist(cur[1], g.kept[1]) > kJump) {
    g.pending = (g.pending && dist(cur[1], g.pending_pos) <= kJump) ? g.pending + 1 : 1;
    std::memcpy(g.pending_pos, cur[1], sizeof(g.pending_pos));
    if (g.pending < kSettleFrames) {
      g.kept_frame = frame_number_;
      g.hold = true;
      ++stats_.headlight_holds;
      return;
    }
  }
  std::memcpy(g.kept, cur, sizeof(g.kept));
  g.kept_frame = frame_number_;
  g.have = true;
  g.pending = 0;
  g.hold = false;
}

// Values worth learning from: a position away from the origin, and direction and up vectors
// that are not along an axis (a zero or axis vector would match unrelated constants).
static bool HeadlightValuesDistinct(const float cur[3][4]) {
  auto nonzero = [](const float* v) { return int(v[0] != 0.0f) + int(v[1] != 0.0f) + int(v[2] != 0.0f); };
  const float* p = cur[1];
  return std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]) > 10.0f && nonzero(p) >= 2 &&
         nonzero(cur[0]) >= 2 && nonzero(cur[2]) >= 2;
}

void Renderer::HeadlightLearn(HeadlightSlots& e, const Shader* s, uint32_t stage,
                              const float* values, uint32_t count) {
  auto& g = headlight_guard_;
  // The direction and up are taken only from shaders that also have the position.
  int16_t found[3] = {-1, -1, -1};
  for (uint32_t c = 0; c < count; ++c) {
    const float* v = values + c * 4;
    for (int k = 0; k < 3; ++k) {
      if (std::memcmp(v, g.cur[k], 12) != 0) continue;
      if (found[k] < 0) found[k] = int16_t(c);
    }
  }
  if (found[1] >= 0) {
    if (e.pos < 0) e.pos = found[1];
    if (e.dir < 0) e.dir = found[0];
    if (e.up < 0) e.up = found[2];
  }
  if (e.pos >= 0 && !e.logged) {
    e.logged = true;
    REXGPU_INFO("[carbon-gpu] headlight guard: {} {:016X} has the second headlight in c{} "
                "(direction c{}, up c{})",
                stage ? "ps" : "vs", s->hash, e.pos, e.dir, e.up);
  }
}

void Renderer::HeadlightFrame(const RegisterFile& regs, const Shader* vs, const Shader* ps) {
  auto& g = headlight_guard_;
  if (g.frame != frame_number_) {
    g.frame = frame_number_;
    g.decided = false;
    g.hold = false;
    g.candidates.clear();
  }
  const Shader* st[2] = {vs, ps};
  float values[256][4];
  uint32_t count = 0;
  // The frame's decision, from the headlight pass or any shader whose slots are known.
  if (!g.decided) {
    for (uint32_t stage = 0; stage < 2 && !g.decided; ++stage) {
      const Shader* s = st[stage];
      if (!s) continue;
      int dir = -1, pos = -1, up = -1;
      if (stage == 1 && s->hash == kHeadlightPs) {
        dir = 1, pos = 3, up = 5;
      } else {
        auto it = headlight_slots_.find(s->hash ^ stage);
        if (it == headlight_slots_.end()) continue;
        dir = it->second.dir, pos = it->second.pos, up = it->second.up;
      }
      if (pos < 0 || dir < 0 || up < 0) continue;
      ReadUploadSlots(regs, s, stage, values, 256, &count);
      if (uint32_t(std::max({dir, pos, up})) >= count) continue;
      float cur[3][4];
      std::memcpy(cur[0], values[dir], 16);
      std::memcpy(cur[1], values[pos], 16);
      std::memcpy(cur[2], values[up], 16);
      HeadlightDecide(cur);
      // Shaders drawn earlier in the frame: compare their kept constants now.
      if (HeadlightValuesDistinct(g.cur)) {
        std::unordered_map<uint64_t, std::array<int16_t, 3>> found;
        for (const auto& cand : g.candidates) {
          float v[4] = {};
          std::memcpy(v, cand.xyz, 12);
          for (int k = 0; k < 3; ++k) {
            if (std::memcmp(v, g.cur[k], 12) != 0) continue;
            auto [f, added] = found.try_emplace(cand.key, std::array<int16_t, 3>{-1, -1, -1});
            if (f->second[k] < 0) f->second[k] = int16_t(cand.slot);
          }
        }
        uint64_t last_key = ~uint64_t(0);
        for (const auto& cand : g.candidates) {
          HeadlightSlots& e = headlight_slots_[cand.key];
          if (cand.key != last_key) {  // a shader's candidates are consecutive: one check each
            last_key = cand.key;
            ++e.checks;
          }
          auto f = found.find(cand.key);
          if (f == found.end() || f->second[1] < 0) continue;
          if (e.pos < 0) e.pos = f->second[1];
          if (e.dir < 0) e.dir = f->second[0];
          if (e.up < 0) e.up = f->second[2];
          if (!e.logged) {
            e.logged = true;
            REXGPU_INFO("[carbon-gpu] headlight guard: {} {:016X} has the second headlight in c{} "
                        "(direction c{}, up c{})",
                        cand.stage ? "ps" : "vs", cand.hash, e.pos, e.dir, e.up);
          }
        }
      }
      g.candidates.clear();
    }
  }
  // Learning: every shader is compared in its first 8 usable frames.
  constexpr uint8_t kChecks = 8;
  for (uint32_t stage = 0; stage < 2; ++stage) {
    const Shader* s = st[stage];
    if (!s || (stage == 1 && s->hash == kHeadlightPs)) continue;
    HeadlightSlots& e = headlight_slots_[s->hash ^ stage];
    // Done once the shader has been compared in kChecks usable frames, or has all three slots.
    if (e.checks >= kChecks || (e.pos >= 0 && e.dir >= 0 && e.up >= 0) ||
        e.last_frame == frame_number_) {
      continue;
    }
    if (g.decided && !HeadlightValuesDistinct(g.cur)) continue;  // nothing to learn from here
    e.last_frame = frame_number_;
    ReadUploadSlots(regs, s, stage, values, 256, &count);
    if (g.decided) {
      ++e.checks;
      HeadlightLearn(e, s, stage, &values[0][0], count);
    } else if (g.candidates.size() < 65536) {
      for (uint32_t c = 0; c < count; ++c) {
        decltype(g.candidates)::value_type cand;
        cand.key = s->hash ^ stage;
        cand.hash = s->hash;
        cand.stage = uint8_t(stage);
        cand.slot = uint16_t(c);
        std::memcpy(cand.xyz, values[c], 12);
        g.candidates.push_back(cand);
      }
    }
  }
}

// carbon_gpu_flash_probe. The first draw of each shader (vertex and pixel, by hash) keeps its
// constants (64 slots) for this frame and the two before. When a frame that the headlight guard
// held is complete, every shader whose slots changed in it far more than between the two frames
// before is logged, with the values, and so are shaders whose draw count changed: whatever
// still lights the scene in those frames shows up there.
void Renderer::FlashProbe(const RegisterFile& regs, const Shader* vs, const Shader* ps) {
  if (flash_frames_[2].frame != frame_number_) {
    // A frame is complete: report it when it was held and the two before were not.
    if (flash_frames_[2].hold && !flash_frames_[1].hold && !flash_frames_[0].hold &&
        flash_frames_[0].frame + 2 == flash_frames_[2].frame && flash_reports_ < 8) {
      ++flash_reports_;
      FlashProbeReport(flash_frames_[0], flash_frames_[1], flash_frames_[2]);
    }
    flash_frames_[0] = std::move(flash_frames_[1]);
    flash_frames_[1] = std::move(flash_frames_[2]);
    flash_frames_[2].shaders.clear();
    flash_frames_[2].frame = frame_number_;
    flash_frames_[2].hold = false;
    flash_frames_[2].draws = 0;
  }
  FlashFrame& f = flash_frames_[2];
  f.hold = f.hold || headlight_guard_.hold;
  ++f.draws;
  const Shader* st[2] = {vs, ps};
  for (uint32_t stage = 0; stage < 2; ++stage) {
    const Shader* s = st[stage];
    if (!s) continue;
    auto [it, added] = f.shaders.try_emplace(s->hash ^ stage);
    ++it->second.draws;
    if (added) ReadUploadSlots(regs, s, stage, it->second.c, 64, &it->second.count);
  }
}

void Renderer::FlashProbeReport(const FlashFrame& before2, const FlashFrame& before,
                                const FlashFrame& held) {
  REXGPU_INFO("[carbon-gpu] flash probe: held frame {} ({} draws; frames before {}, {})", held.frame,
              held.draws, before.draws, before2.draws);
  uint32_t lines = 0;
  for (const auto& [key, h] : held.shaders) {
    if (lines >= 40) break;
    auto b = before.shaders.find(key);
    auto b2 = before2.shaders.find(key);
    if (b == before.shaders.end()) {
      REXGPU_INFO("[carbon-gpu] flash probe:   {:016X} (key) only in the held frame, {} draws", key, h.draws);
      ++lines;
      continue;
    }
    if (b->second.draws != h.draws) {
      REXGPU_INFO("[carbon-gpu] flash probe:   {:016X} (key) draws {} -> {}", key, b->second.draws, h.draws);
      ++lines;
    }
    if (b2 == before2.shaders.end()) continue;
    const uint32_t n = std::min({h.count, b->second.count, b2->second.count});
    for (uint32_t c = 0; c < n; ++c) {
      float jump = 0.0f, normal = 0.0f, scale = 0.0f;
      for (int k = 0; k < 4; ++k) {
        jump = std::max(jump, std::fabs(h.c[c][k] - b->second.c[c][k]));
        normal = std::max(normal, std::fabs(b->second.c[c][k] - b2->second.c[c][k]));
        scale = std::max(scale, std::fabs(b->second.c[c][k]));
      }
      if (jump > 0.05f && jump > 4.0f * normal && jump > 0.1f * scale) {
        REXGPU_INFO("[carbon-gpu] flash probe:   {:016X} (key) c{}: {} {} {} {} -> {} {} {} {} "
                    "(change before {:.3f})",
                    key, c, b->second.c[c][0], b->second.c[c][1], b->second.c[c][2], b->second.c[c][3],
                    h.c[c][0], h.c[c][1], h.c[c][2], h.c[c][3], normal);
        if (++lines >= 40) break;
      }
    }
  }
  for (const auto& [key, b] : before.shaders) {
    if (lines >= 40) break;
    if (!held.shaders.count(key)) {
      REXGPU_INFO("[carbon-gpu] flash probe:   {:016X} (key) missing from the held frame ({} draws before)",
                  key, b.draws);
      ++lines;
    }
  }
}

// carbon_gpu_light_watch: per frame, the distinct pixel shader constant sets of the watched
// shaders go to light_watch.bin (records of LightWatchRecord, after the 8-byte "CLWT0001").
void Renderer::LightWatch(const RegisterFile& regs, const Shader* vs, const Shader* ps,
                          const DrawInfo& info) {
  const std::string& list = REXCVAR_GET(carbon_gpu_light_watch);
  if (list != light_watch_text_) {
    light_watch_text_ = list;
    light_watch_ps_.clear();
    size_t at = 0;
    while (at < list.size()) {
      size_t end = list.find(',', at);
      if (end == std::string::npos) end = list.size();
      std::string item = list.substr(at, end - at);
      item.erase(std::remove_if(item.begin(), item.end(), ::isspace), item.end());
      if (!item.empty()) {
        light_watch_ps_.push_back(std::strtoull(item.c_str(), nullptr, 16));
      }
      at = end + 1;
    }
  }
  if (light_watch_ps_.empty() ||
      std::find(light_watch_ps_.begin(), light_watch_ps_.end(), ps->hash) == light_watch_ps_.end()) {
    return;
  }
  if (!light_watch_file_) {
    if (light_watch_failed_) return;
    light_watch_file_ = std::fopen("light_watch.bin", "wb");
    if (!light_watch_file_) {
      light_watch_failed_ = true;
      REXGPU_WARN("[carbon-gpu] light watch: could not open light_watch.bin");
      return;
    }
    std::fwrite("CLWT0001", 1, 8, light_watch_file_);
    REXGPU_INFO("[carbon-gpu] light watch: writing light_watch.bin for {}", list);
  }
  if (light_sets_frame_ != frame_number_) {
    FlushLightWatch();
    light_sets_frame_ = frame_number_;
    // The first watched draw of the frame: its vertex shader constants (slots c0-c63, as the
    // dumped GLSL names them) to light_watch_vs.bin, with where in the frame the draw came.
    if (!light_watch_vs_file_ && !light_watch_failed_) {
      light_watch_vs_file_ = std::fopen("light_watch_vs.bin", "wb");
      if (light_watch_vs_file_) std::fwrite("CLWV0001", 1, 8, light_watch_vs_file_);
    }
    if (light_watch_vs_file_ && vs && light_watch_vs_records_ < kLightWatchMaxRecords) {
      LightWatchVsRecord v = {};
      v.frame = frame_number_;
      v.vs = vs->hash;
      v.ps = ps->hash;
      v.draw_index = light_frame_draws_;
      v.prev_frame_draws = light_prev_frame_draws_;
      const auto& vt = vs->translated;
      const bool vpacked = vt.float_constants_compact && !vt.float_constant_map.empty();
      v.count = vpacked ? uint32_t(std::min<size_t>(vt.float_constant_map.size(), 64))
                        : std::min<uint32_t>(vt.float_constant_count, 64);
      for (uint32_t c = 0; c < v.count; ++c) {
        const uint32_t reg = vpacked ? vt.float_constant_map[c] : c;
        std::memcpy(v.c[c], &regs.values[kRegFloatConstants + reg * 4], 16);
      }
      std::fwrite(&v, sizeof(v), 1, light_watch_vs_file_);
      if (++light_watch_vs_records_ % 300 == 0) std::fflush(light_watch_vs_file_);
    }
  }
  LightWatchRecord rec = {};
  rec.frame = frame_number_;
  rec.ps = ps->hash;
  // c<n> as the dumped GLSL names it: register n, or float_constant_map[n] when packed.
  const auto& t = ps->translated;
  const bool packed = t.float_constants_compact && !t.float_constant_map.empty();
  for (uint32_t c = 0; c < 16; ++c) {
    if (packed && c >= t.float_constant_map.size()) break;
    const uint32_t reg = packed ? t.float_constant_map[c] : c;
    std::memcpy(rec.c[c], &regs.values[kRegFloatConstants + 1024 + reg * 4], 16);
  }
  for (LightWatchRecord& s : light_sets_) {
    if (s.ps == rec.ps && std::memcmp(s.c, rec.c, sizeof(rec.c)) == 0) {
      ++s.draws;
      s.indices += info.index_count;
      return;
    }
  }
  if (light_sets_.size() >= 4) {  // c1-c5 are the same in every set of a frame
    return;
  }
  rec.time = NowSeconds();
  rec.draws = 1;
  rec.indices = info.index_count;
  light_sets_.push_back(rec);
}

void Renderer::FlushLightWatch() {
  if (!light_watch_file_ || light_sets_.empty()) {
    light_sets_.clear();
    return;
  }
  if (light_watch_records_ < kLightWatchMaxRecords) {
    std::fwrite(light_sets_.data(), sizeof(LightWatchRecord), light_sets_.size(), light_watch_file_);
    light_watch_records_ += uint32_t(light_sets_.size());
    if (++light_watch_flushes_ % 300 == 0) {
      std::fflush(light_watch_file_);
    }
  }
  light_sets_.clear();
}

void Renderer::Draw(const RegisterFile& regs, Shader* vs, Shader* ps, const DrawInfo& info) {
  struct Timer {
    double& total;
    double start = NowSeconds();
    ~Timer() { total += NowSeconds() - start; }
  } draw_timer{stats_.draw_s};
  struct FrameTimer {
    double& total;
    double start = NowSeconds();
    ~FrameTimer() { total += NowSeconds() - start; }
  } frame_draw_timer{frame_draw_s_};
  // Phase clock: each Mark(p) charges the time since the previous mark to phase p.
  const bool profile = REXCVAR_GET(carbon_gpu_draw_profile);
  double phase_t = profile ? NowSeconds() : 0.0;
  auto Mark = [&](int p) {
    if (profile) {
      double n = NowSeconds();
      stats_.phase_s[p] += n - phase_t;
      phase_t = n;
    }
  };
  upload_kind_ = 4;
  using namespace rex::graphics;
  if (!BeginFrame()) {
    return;
  }
  ++stats_.draws;
  if (!vs || !vs->translated_ok || !info.index_count) {
    Skip(kSkipNoShader);
    return;
  }
  auto edram_mode = regs.Get<reg::RB_MODECONTROL>().edram_mode;
  if (edram_mode != xenos::EdramMode::kColorDepth && edram_mode != xenos::EdramMode::kDepthOnly) {
    Skip(kSkipEdramMode);
    return;
  }
  if (ps && !ps->translated_ok) {
    Skip(kSkipPsFailed);
    return;
  }
  if (vs->translated.uses_memexport && !vs->translated.interpolators_written) {
    // Memory export only: no visible output.
    Skip(kSkipMemexport);
    return;
  }

  // Primitive type.
  VkPrimitiveTopology topology;
  bool restart_allowed = false;
  enum class Expand { kNone, kQuadList, kTriangleFan, kLineLoop, kRectList } expand = Expand::kNone;
  switch (info.primitive_type) {
    case xenos::PrimitiveType::kPointList:
      topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
      break;
    case xenos::PrimitiveType::kLineList:
      topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
      break;
    case xenos::PrimitiveType::kLineStrip:
      topology = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
      restart_allowed = true;
      break;
    case xenos::PrimitiveType::kTriangleList:
      topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
      break;
    case xenos::PrimitiveType::kTriangleStrip:
      topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
      restart_allowed = true;
      break;
    case xenos::PrimitiveType::kTriangleFan:
      topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
      expand = Expand::kTriangleFan;
      break;
    case xenos::PrimitiveType::kQuadList:
      topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
      expand = Expand::kQuadList;
      break;
    case xenos::PrimitiveType::kLineLoop:
      topology = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
      expand = Expand::kLineLoop;
      break;
    case xenos::PrimitiveType::kRectangleList:
      topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
      expand = Expand::kRectList;
      break;
    default: {
      static uint32_t logged = 0;
      if (logged < 8) {
        ++logged;
        REXGPU_WARN("[carbon-gpu] unsupported primitive type {:02X}",
                    uint32_t(info.primitive_type));
      }
      Skip(kSkipPrimitive);
      return;
    }
  }

  if (ps) {
    const std::string& list = REXCVAR_GET(carbon_gpu_skip_ps);
    if (list != skip_ps_text_) {
      skip_ps_text_ = list;
      skip_ps_.clear();
      size_t at = 0;
      while (at < list.size()) {
        size_t end = list.find(',', at);
        if (end == std::string::npos) end = list.size();
        std::string item = list.substr(at, end - at);
        item.erase(std::remove_if(item.begin(), item.end(), ::isspace), item.end());
        if (!item.empty()) {
          skip_ps_.insert(std::strtoull(item.c_str(), nullptr, 16));
        }
        at = end + 1;
      }
      REXGPU_INFO("[carbon-gpu] skipping the draws of {} pixel shader(s): {}", skip_ps_.size(), list);
    }
    if (!skip_ps_.empty() && skip_ps_.count(ps->hash)) {
      Skip(kSkipNoTarget);
      return;
    }
    if (!REXCVAR_GET(carbon_gpu_light_watch).empty()) {
      if (light_count_frame_ != frame_number_) {
        light_prev_frame_draws_ = light_frame_draws_;
        light_frame_draws_ = 0;
        light_count_frame_ = frame_number_;
      }
      LightWatch(regs, vs, ps, info);
      ++light_frame_draws_;
    }
  }

  // The bloom blur chain is 6-8 full-screen passes of 8 scattered texture reads each;
  // on phone GPUs they cost more than the whole scene for a subtle glow.
  if (!bloom_enabled_ && ps) {
    switch (ps->hash) {
      case 0xF84B05E744D442E8ull:
      case 0x2047A91B3C7E8F62ull:
      case 0x56B15EE1C23228EEull:
      case 0xA25318EF353C6AD7ull:
        Skip(kSkipNoTarget);
        return;
      default:
        break;
    }
  }

  // Render targets.
  auto surface = regs.Get<reg::RB_SURFACE_INFO>();
  uint32_t pitch = surface.surface_pitch;
  if (!pitch) {
    Skip(kSkipNoPitch);
    return;
  }
  // Height needed: the bottom of the scissor, or of the viewport when that is
  // higher up. Screen-space draws often leave the scissor at its 8192 default,
  // so the EDRAM layout of the bound targets caps it further below.
  uint32_t needed_height;
  {
    auto wtl = regs.Get<reg::PA_SC_WINDOW_SCISSOR_TL>();
    auto wbr = regs.Get<reg::PA_SC_WINDOW_SCISSOR_BR>();
    auto sbr = regs.Get<reg::PA_SC_SCREEN_SCISSOR_BR>();
    int32_t window_y = regs.Get<reg::PA_SC_WINDOW_OFFSET>().window_y_offset;
    int32_t bottom = int32_t(wbr.br_y) + (wtl.window_offset_disable ? 0 : window_y);
    bottom = std::min(bottom, int32_t(sbr.br_y));
    auto vte = regs.Get<reg::PA_CL_VTE_CNTL>();
    if (vte.vport_y_scale_ena) {
      float sy = std::fabs(regs.GetFloat(XE_GPU_REG_PA_CL_VPORT_YSCALE));
      float oy = vte.vport_y_offset_ena ? regs.GetFloat(XE_GPU_REG_PA_CL_VPORT_YOFFSET) : 0.0f;
      float vp_bottom = oy + sy;
      if (regs.Get<reg::PA_SU_SC_MODE_CNTL>().vtx_window_offset_enable) {
        vp_bottom += float(window_y);
      }
      if (vp_bottom > 0.0f && vp_bottom < 8192.0f) {
        bottom = std::min(bottom, int32_t(std::ceil(vp_bottom)));
      }
    }
    needed_height = uint32_t(std::clamp<int32_t>(bottom, 1, 8192));
  }
  // Rows a target can have before it runs into the next bound target (or the
  // end of the 2048-tile EDRAM). Tiles are 80x16 samples of 32 bits.
  auto msaa = surface.msaa_samples;
  uint32_t edram_bases[5] = {};
  uint32_t edram_base_count = 0;
  auto edram_rows = [&](uint32_t base, bool wide) {
    uint32_t limit = 2048;
    for (uint32_t i = 0; i < edram_base_count; ++i) {
      if (edram_bases[i] > base && edram_bases[i] < limit) limit = edram_bases[i];
    }
    if (base >= limit) return 16u;
    uint32_t tile_w = 80 >> ((msaa == xenos::MsaaSamples::k4X ? 1 : 0) + (wide ? 1 : 0));
    uint32_t tile_h = msaa != xenos::MsaaSamples::k1X ? 8 : 16;
    uint32_t tiles_per_strip = (pitch + tile_w - 1) / tile_w;
    return std::max((limit - base) / tiles_per_strip * tile_h, 16u);
  };
  PassState pass;
  uint32_t color_write_masks[4] = {};
  uint32_t ps_colors = ps ? ps->translated.colors_written : 0;
  auto color_mask = regs[XE_GPU_REG_RB_COLOR_MASK];
  auto depth_control = regs.Get<reg::RB_DEPTHCONTROL>();
  bool depth_used = depth_control.z_enable || depth_control.stencil_enable;
  auto di = regs.Get<reg::RB_DEPTH_INFO>();
  reg::RB_COLOR_INFO color_infos[4];
  bool color_used[4] = {};
  if (edram_mode == xenos::EdramMode::kColorDepth) {
    for (uint32_t i = 0; i < 4; ++i) {
      uint32_t mask = (color_mask >> (i * 4)) & 0xF;
      if (!mask || !(ps_colors & (1u << i))) {
        continue;
      }
      color_infos[i].value = regs[kColorInfoRegs[i]];
      color_used[i] = true;
      color_write_masks[i] = mask;
      edram_bases[edram_base_count++] = color_infos[i].color_base;
    }
  }
  if (depth_used) {
    edram_bases[edram_base_count++] = di.depth_base;
  }
  for (uint32_t i = 0; i < 4; ++i) {
    if (!color_used[i]) continue;
    const auto& ci = color_infos[i];
    pass.color[i] =
        GetRenderTarget(false, ci.color_base, pitch, uint32_t(ci.color_format),
                        std::min(needed_height,
                                 edram_rows(ci.color_base, xenos::IsColorRenderTargetFormat64bpp(ci.color_format))));
  }
  if (depth_used) {
    pass.depth = GetRenderTarget(true, di.depth_base, pitch, uint32_t(di.depth_format),
                                 std::min(needed_height, edram_rows(di.depth_base, false)));
  }
  bool any_target = pass.depth != nullptr;
  for (auto* c : pass.color) any_target |= c != nullptr;
  if (!any_target) {
    if (tracing_) {
      REXGPU_WARN(
          "[carbon-gpu] trace: no target: edram mode {} color mask {:04X} ps {:016X} colors {:X} "
          "depthcontrol {:08X} prim {:02X} count {}",
          uint32_t(edram_mode), color_mask, ps ? ps->hash : 0, ps_colors,
          regs[XE_GPU_REG_RB_DEPTHCONTROL], uint32_t(info.primitive_type), info.index_count);
    }
    Skip(kSkipNoTarget);
    return;
  }
  pass.width = UINT32_MAX;
  pass.height = UINT32_MAX;
  uint32_t hinted_rows = UINT32_MAX;
  for (auto* c : pass.color) {
    if (c) {
      pass.width = std::min(pass.width, c->lw);
      pass.height = std::min(pass.height, c->lh);
      if (c->used_rows) hinted_rows = std::min(hinted_rows, c->used_rows);
    }
  }
  if (pass.depth) {
    pass.width = std::min(pass.width, pass.depth->lw);
    pass.height = std::min(pass.height, pass.depth->lh);
    if (pass.depth->used_rows) hinted_rows = std::min(hinted_rows, pass.depth->used_rows);
  }
  pass.height = std::min(pass.height, hinted_rows);

  // Car reflection faces (280-pitch target with depth) and the mirror (640-pitch
  // 8888 target with depth) can be updated less often than the main view.
  // reflection_faces_ = 0 skips every face: in Race Wars the resolves of the six 256x256 faces
  // (06AB2000-06BF2000) were overwritten before any texture read them 257.33 times out of 257.42
  // (the "overwritten before sampled" counter), as zofo007's NFS-Carbon-NX also found. That is
  // 170-360 draws per frame less for the renderer. On the console the car paint reflects a little
  // less with 0, so the game does read the cube now and then; 1 keeps it fresh every 6 frames.
  if (pass.color[0] && pass.depth && !pass.color[1]) {
    const RenderTarget* c0 = pass.color[0];
    bool throttle = false;
    // Read live: the game's Options screen (Video) changes them during play.
    reflection_faces_ = REXCVAR_GET(carbon_gpu_reflection_faces);
    mirror_half_rate_ = REXCVAR_GET(carbon_gpu_mirror_half_rate);
    if (c0->pitch == 280 && reflection_faces_ < 6) {
      uint32_t face = cube_face_in_frame_ % 6;
      uint32_t first = uint32_t((frame_number_ * uint64_t(reflection_faces_)) % 6);
      throttle = (face + 6 - first) % 6 >= uint32_t(reflection_faces_);
    } else if (mirror_half_rate_ && c0->pitch == 640 && c0->guest_format == 0 &&
               (frame_number_ & 1)) {
      throttle = true;
    }
    if (throttle) {
      skip_resolve_rt_ = pass.color[0];
      ++stats_.throttled;
      Skip(kSkipNoTarget);
      return;
    }
  }

  // Debug cycle: 0 normal, 1 post passes with a 1-pixel scissor, 2 post passes with an
  // empty pixel shader, 3 post passes skipped entirely.
  bool debug_tiny = false, debug_null_ps = false;
  if (REXCVAR_GET(carbon_gpu_debug_cycle)) {
    uint32_t mode = uint32_t(NowSeconds() / 10.0) & 3;
    debug_mode_ = mode;
    bool small_pass = !pass.depth && pass.width <= 640;
    if (small_pass) {
      if (mode == 1) debug_tiny = true;
      if (mode == 2) debug_null_ps = true;
      if (mode == 3) {
        Skip(kSkipNoTarget);
        return;
      }
    }
  }

  if (ps && !pass.depth && REXCVAR_GET(carbon_gpu_post_census)) {
    PostCensus& c = post_census_[ps->hash];
    if (!c.draws) {
      const std::string& b = ps->translated.body;
      for (size_t at = b.find("xe_tex_post("); at != std::string::npos;
           at = b.find("xe_tex_post(", at + 1)) {
        ++c.reads;
      }
      c.vs_hash = vs ? vs->hash : 0;
    }
    ++c.draws;
    c.width = pass.width;
    c.height = pass.height;
  }

  Mark(0);  // state, render targets (and the fence wait of a new frame)
  // Shaders.
  auto program_cntl = regs.Get<reg::SQ_PROGRAM_CNTL>();
  uint32_t interpolators = std::min<uint32_t>(16, program_cntl.vs_export_count + 1);
  if (ps) {
    interpolators = std::min<uint32_t>(interpolators, program_cntl.ps_num_reg + 1);
  } else {
    interpolators = 0;
  }
  VertexShaderVariant vs_variant;
  vs_variant.interpolator_count = interpolators;
  vs_variant.rect_list = expand == Expand::kRectList;
  auto clip_cntl = regs.Get<reg::PA_CL_CLIP_CNTL>();
  const uint32_t ucp_mask = clip_cntl.clip_disable ? 0u : uint32_t(clip_cntl.ucp_ena);
  vs_variant.clip_planes = ucp_mask && !vs_variant.rect_list &&
                           REXCVAR_GET(carbon_gpu_user_clip_planes) &&
                           vulkan_device_->properties().shaderClipDistance;
  if (ucp_mask) {
    ++stats_.ucp_draws;
    stats_.ucp_masks |= ucp_mask;
    if (!ucp_logged_) {
      ucp_logged_ = true;
      REXGPU_INFO("[carbon-gpu] the game uses user clip planes (mask {:02X}, ps_ucp_mode {}){}",
                  ucp_mask, uint32_t(clip_cntl.ps_ucp_mode),
                  vs_variant.clip_planes ? "" : ": not applied");
    }
  }
  VkShaderModule vs_module = GetVertexShaderModule(vs, vs_variant);
  VkShaderModule ps_module = null_ps_module_;
  if (ps) {
    PixelShaderVariant ps_variant;
    ps_variant.interpolator_count = interpolators;
    // SQ_INTERPOLATOR_CNTL.param_shade is not used for flat shading: the game
    // leaves bits set for texture coordinates (boot movies sampled one texel).
    // Everything is interpolated smoothly, as in the SDK's Xenos backends.
    ps_variant.flat_mask = 0;
    ps_variant.param_gen = program_cntl.param_gen != 0;
    ps_variant.param_gen_index = ps_variant.param_gen
                                     ? regs.Get<reg::SQ_CONTEXT_MISC>().param_gen_pos
                                     : 0;
    ps_module = GetPixelShaderModule(ps, ps_variant);
    if (debug_null_ps) ps_module = null_ps_module_;
  }
  if (!vs_module || !ps_module) {
    Skip(kSkipModules);
    return;
  }

  // Pipeline state.
  PipelineKey key = {};
  key.vs = vs_module;
  key.ps = ps_module;
  key.vs_textures = vs->translated.texture_descriptor_count;
  key.ps_textures = ps ? ps->translated.texture_descriptor_count : 0;
  for (uint32_t i = 0; i < 4; ++i) {
    key.color_formats[i] = pass.color[i] ? uint32_t(pass.color[i]->format) : 0;
    key.write_mask[i] = color_write_masks[i];
  }
  key.depth_format = pass.depth ? uint32_t(pass.depth->format) : 0;
  key.topology = uint32_t(topology);
  auto mode = regs.Get<reg::PA_SU_SC_MODE_CNTL>();
  key.primitive_restart = restart_allowed && mode.multi_prim_ib_ena && info.indexed;
  bool is_triangles = topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST ||
                      topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
  uint32_t cull = 0;
  if (is_triangles && expand != Expand::kRectList) {
    if (mode.cull_front) cull |= VK_CULL_MODE_FRONT_BIT;
    if (mode.cull_back) cull |= VK_CULL_MODE_BACK_BIT;
  }
  if (cull == VK_CULL_MODE_FRONT_AND_BACK) {
    Skip(kSkipCullAll);
    return;
  }
  key.cull_mode = cull;
  key.depth_clamp = vulkan_device_->properties().depthClamp &&
                    (clip_cntl.clip_disable || REXCVAR_GET(carbon_gpu_always_depth_clamp));
  // face: 0 = front is CCW, 1 = front is CW (screen space, y down like Vulkan).
  key.front_face = mode.face ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
  key.polygon_mode = VK_POLYGON_MODE_FILL;
  if (mode.poly_mode == xenos::PolygonModeEnable::kDualMode && is_triangles &&
      vulkan_device_->properties().fillModeNonSolid) {
    xenos::PolygonType type = mode.cull_front ? mode.polymode_back_ptype : mode.polymode_front_ptype;
    if (type == xenos::PolygonType::kLines) key.polygon_mode = VK_POLYGON_MODE_LINE;
    if (type == xenos::PolygonType::kPoints) key.polygon_mode = VK_POLYGON_MODE_POINT;
  }
  bool poly_offset = is_triangles ? (mode.poly_offset_front_enable || mode.poly_offset_back_enable)
                                  : mode.poly_offset_para_enable;
  key.depth_bias = poly_offset && pass.depth;
  if (pass.depth) {
    key.depth_test = depth_control.z_enable;
    key.depth_write = depth_control.z_enable && depth_control.z_write_enable;
    key.depth_compare = depth_control.z_enable ? ToVkCompare(depth_control.zfunc) : VK_COMPARE_OP_ALWAYS;
    key.stencil_test = depth_control.stencil_enable;
    if (depth_control.stencil_enable) {
      key.stencil_front[0] = ToVkStencilOp(depth_control.stencilfail);
      key.stencil_front[1] = ToVkStencilOp(depth_control.stencilzpass);
      key.stencil_front[2] = ToVkStencilOp(depth_control.stencilzfail);
      key.stencil_front[3] = ToVkCompare(depth_control.stencilfunc);
      if (depth_control.backface_enable) {
        key.stencil_back[0] = ToVkStencilOp(depth_control.stencilfail_bf);
        key.stencil_back[1] = ToVkStencilOp(depth_control.stencilzpass_bf);
        key.stencil_back[2] = ToVkStencilOp(depth_control.stencilzfail_bf);
        key.stencil_back[3] = ToVkCompare(depth_control.stencilfunc_bf);
      } else {
        std::memcpy(key.stencil_back, key.stencil_front, sizeof(key.stencil_back));
      }
    }
  }
  for (uint32_t i = 0; i < 4; ++i) {
    if (!pass.color[i]) {
      continue;
    }
    reg::RB_BLENDCONTROL bc;
    bc.value = regs[kBlendControlRegs[i]];
    bool enable = !(bc.color_srcblend == xenos::BlendFactor::kOne &&
                    bc.color_destblend == xenos::BlendFactor::kZero &&
                    bc.color_comb_fcn == xenos::BlendOp::kAdd &&
                    bc.alpha_srcblend == xenos::BlendFactor::kOne &&
                    bc.alpha_destblend == xenos::BlendFactor::kZero &&
                    bc.alpha_comb_fcn == xenos::BlendOp::kAdd);
    key.blend[i][0] = enable;
    if (enable) {
      key.blend[i][1] = ToVkBlendFactor(bc.color_srcblend);
      key.blend[i][2] = ToVkBlendFactor(bc.color_destblend);
      key.blend[i][3] = ToVkBlendOp(bc.color_comb_fcn);
      key.blend[i][4] = ToVkBlendFactor(bc.alpha_srcblend);
      key.blend[i][5] = ToVkBlendFactor(bc.alpha_destblend);
      key.blend[i][6] = ToVkBlendOp(bc.alpha_comb_fcn);
    }
  }
  auto color_control = regs.Get<reg::RB_COLORCONTROL>();
  key.alpha_to_coverage = 0;
  VkPipeline pipeline = GetPipeline(key);
  if (!pipeline) {
    Skip(kSkipPipeline);
    return;
  }

  Mark(1);  // shaders and pipeline
  // ---- Uploads (all in one chunk) ----
  // Only the header is cleared: the per-fetch arrays are written for the entries
  // the shaders use, and only those entries are uploaded.
  DrawConstants consts;
  std::memset(&consts, 0, offsetof(DrawConstants, vfetch));
  std::memcpy(consts.bools, &regs.values[kRegBoolConstants], sizeof(consts.bools));
  std::memcpy(consts.loops, &regs.values[kRegLoopConstants], sizeof(consts.loops));
  consts.vtx[1] = regs[XE_GPU_REG_VGT_INDX_OFFSET] & 0xFFFFFF;
  consts.vtx[2] = regs[XE_GPU_REG_VGT_MIN_VTX_INDX] & 0xFFFFFF;
  consts.vtx[3] = regs[XE_GPU_REG_VGT_MAX_VTX_INDX] & 0xFFFFFF;
  if (vs_variant.clip_planes) {
    consts.clip[0] = ucp_mask;
    for (uint32_t i = 0; i < 6 * 4; ++i) {
      consts.ucp[i] = regs.GetFloat(XE_GPU_REG_PA_CL_UCP_0_X + i);
    }
  }
  if (consts.vtx[3] < consts.vtx[2]) {
    consts.vtx[3] = 0xFFFFFF;
  }
  consts.vtx2[0] = 0xFFFFFFFFu;
  consts.alpha_test[0] = regs.GetFloat(XE_GPU_REG_RB_ALPHA_REF);
  consts.alpha_test[1] = float(uint32_t(color_control.alpha_func));
  consts.alpha_test[2] = color_control.alpha_test_enable && pass.color[0] ? 1.0f : 0.0f;
  VkViewport viewport;
  VkRect2D scissor;
  ComputeViewport(regs, pass.width, pass.height, consts, viewport, scissor);
  if (debug_tiny) {
    scissor = {{0, 0}, {1, 1}};
  }
  if (!scissor.extent.width || !scissor.extent.height) {
    Skip(kSkipScissor);
    return;
  }
  {
    const int32_t x0 = scissor.offset.x, y0 = scissor.offset.y;
    const int32_t x1 = x0 + int32_t(scissor.extent.width), y1 = y0 + int32_t(scissor.extent.height);
    if (!pass_box_valid_) {
      pass_box_[0] = x0, pass_box_[1] = y0, pass_box_[2] = x1, pass_box_[3] = y1;
      pass_box_valid_ = true;
    } else {
      pass_box_[0] = std::min(pass_box_[0], x0), pass_box_[1] = std::min(pass_box_[1], y0);
      pass_box_[2] = std::max(pass_box_[2], x1), pass_box_[3] = std::max(pass_box_[3], y1);
    }
  }

  // Estimate the upload size so the draw fits in one chunk.
  VkDeviceSize estimate = 4096 * 2 + sizeof(DrawConstants) + 3 * 256;
  for (uint32_t i = 0; i < 96; ++i) {
    if (!arena_buffer_ && (vs->translated.vfetch_used[i >> 5] & (1u << (i & 31)))) {
      estimate += (VkDeviceSize(regs.GetVertexFetch(i).size) << 2) + 32;
    }
  }
  estimate += VkDeviceSize(info.index_count) * 8 + 64;
  ReserveUpload(std::min(estimate, chunk_size_ - 2048));

  Mark(0);
  upload_kind_ = 3;
  // Textures (may record uploads in the upload command buffer).
  VkDescriptorSet vs_set = VK_NULL_HANDLE, ps_set = VK_NULL_HANDLE;
  BindTextures(regs, vs, 1, consts, vs_set);
  if (ps) {
    BindTextures(regs, ps, 2, consts, ps_set);
  }

  Mark(2);  // textures
  upload_kind_ = 1;
  // Indices.
  uint32_t host_count = info.index_count;
  bool host_indexed = false;
  VkIndexType index_type = VK_INDEX_TYPE_UINT32;
  VkBuffer index_buffer = VK_NULL_HANDLE;
  VkDeviceSize index_offset = 0;
  uint32_t reset_index = regs[XE_GPU_REG_VGT_MULTI_PRIM_IB_RESET_INDX] & 0xFFFFFF;
  const uint8_t* guest_indices =
      info.indexed ? physical_base_ + (info.index_base & 0x1FFFFFFF) : nullptr;
  uint32_t available = info.indexed ? info.index_buffer_size_bytes /
                                          (info.index_format == xenos::IndexFormat::kInt16 ? 2 : 4)
                                    : info.index_count;
  uint32_t count = std::min(info.index_count, available);
  auto read_index = [&](uint32_t i) -> uint32_t {
    if (!info.indexed) {
      return i;
    }
    if (info.index_format == xenos::IndexFormat::kInt16) {
      uint16_t v;
      std::memcpy(&v, guest_indices + i * 2, 2);
      if (info.index_endian == xenos::Endian::k8in16 || info.index_endian == xenos::Endian::k8in32) {
        v = ByteSwap16(v);
      }
      return v;
    }
    uint32_t v;
    std::memcpy(&v, guest_indices + i * 4, 4);
    return GpuSwap32(v, info.index_endian);
  };
  // The vertices the indices reach, so only that part of each buffer is copied.
  VertexRange vertex_range;
  bool indices_done = false;
  const uint32_t index_offset_v = regs[XE_GPU_REG_VGT_INDX_OFFSET] & 0xFFFFFF;
  if (info.indexed && expand == Expand::kNone && count) {
    // Plain indexed draw: convert straight into the upload buffer and take the
    // vertex range from the same pass.
    const bool is16 = info.index_format == xenos::IndexFormat::kInt16;
    UploadAllocation a = Upload(VkDeviceSize(count) * (is16 ? 2 : 4) + 4, 16);
    uint32_t lo = 0, hi = 0;
    if (is16) {
      bool swap = info.index_endian == xenos::Endian::k8in16 ||
                  info.index_endian == xenos::Endian::k8in32;
      ConvertIndices16(guest_indices, reinterpret_cast<uint16_t*>(a.ptr), count, swap,
                       key.primitive_restart != 0, reset_index & 0xFFFF, lo, hi);
      index_type = VK_INDEX_TYPE_UINT16;
    } else {
      ConvertIndices32(guest_indices, reinterpret_cast<uint32_t*>(a.ptr), count, info.index_endian,
                       key.primitive_restart != 0, reset_index, lo, hi);
      index_type = VK_INDEX_TYPE_UINT32;
    }
    index_buffer = a.buffer;
    index_offset = a.offset;
    host_indexed = true;
    host_count = count;
    indices_done = true;
    if (lo <= hi) {
      vertex_range.known = true;
      vertex_range.min_index = lo + index_offset_v;
      vertex_range.max_index = hi + index_offset_v;
    }
  } else if (!info.indexed) {
    vertex_range.known = count > 0;
    vertex_range.min_index = index_offset_v;
    vertex_range.max_index = index_offset_v + (count ? count - 1 : 0);
  } else if (count) {
    uint32_t lo_i = UINT32_MAX, hi_i = 0;
    bool restart = key.primitive_restart != 0;
    uint32_t reset_mask = info.index_format == xenos::IndexFormat::kInt16 ? 0xFFFF : 0xFFFFFF;
    for (uint32_t i = 0; i < count; ++i) {
      uint32_t v = read_index(i) & reset_mask;
      if (restart && v == (reset_index & reset_mask)) continue;
      lo_i = std::min(lo_i, v);
      hi_i = std::max(hi_i, v);
    }
    if (lo_i <= hi_i) {
      vertex_range.known = true;
      vertex_range.min_index = lo_i + index_offset_v;
      vertex_range.max_index = hi_i + index_offset_v;
    }
  }
  Mark(3);  // indices and the vertex range
  upload_kind_ = 0;
  if (!SetupVertexData(regs, vs, consts, vertex_range)) {
    // Chunk switched mid-way; retry once in the fresh chunk.
    if (!SetupVertexData(regs, vs, consts, vertex_range)) {
      Skip(kSkipVertices);
      return;
    }
  }
  if (indices_done) {
    // Already converted above.
  } else if (expand == Expand::kRectList) {
    uint32_t rects = count / 3;
    host_count = rects * 6;
    if (info.indexed) {
      UploadAllocation a = Upload(VkDeviceSize(rects) * 3 * 4 + 16, 16);
      uint32_t* dst = reinterpret_cast<uint32_t*>(a.ptr);
      for (uint32_t i = 0; i < rects * 3; ++i) dst[i] = read_index(i);
      consts.vtx2[0] = uint32_t(a.offset / 4);
    }
  } else if (expand != Expand::kNone) {
    std::vector<uint32_t>& out = scratch_indices_;
    out.clear();
    if (expand == Expand::kQuadList) {
      uint32_t quads = count / 4;
      out.reserve(quads * 6);
      for (uint32_t q = 0; q < quads; ++q) {
        uint32_t b = q * 4;
        uint32_t i0 = read_index(b), i1 = read_index(b + 1), i2 = read_index(b + 2),
                 i3 = read_index(b + 3);
        out.insert(out.end(), {i0, i1, i2, i0, i2, i3});
      }
    } else if (expand == Expand::kTriangleFan) {
      if (count >= 3) {
        uint32_t i0 = read_index(0);
        for (uint32_t i = 1; i + 1 < count; ++i) {
          out.insert(out.end(), {i0, read_index(i), read_index(i + 1)});
        }
      }
    } else {  // Line loop.
      for (uint32_t i = 0; i < count; ++i) out.push_back(read_index(i));
      if (count) out.push_back(read_index(0));
    }
    host_count = uint32_t(out.size());
    if (host_count) {
      UploadAllocation a = Upload(VkDeviceSize(host_count) * 4, 16);
      std::memcpy(a.ptr, out.data(), size_t(host_count) * 4);
      index_buffer = a.buffer;
      index_offset = a.offset;
      host_indexed = true;
    }
  } else if (info.indexed) {
    host_count = count;
    bool is16 = info.index_format == xenos::IndexFormat::kInt16;
    UploadAllocation a = Upload(VkDeviceSize(count) * (is16 ? 2 : 4) + 4, 16);
    if (is16) {
      uint16_t* dst = reinterpret_cast<uint16_t*>(a.ptr);
      for (uint32_t i = 0; i < count; ++i) {
        uint32_t v = read_index(i);
        dst[i] = key.primitive_restart && v == (reset_index & 0xFFFF) ? 0xFFFF : uint16_t(v);
      }
      index_type = VK_INDEX_TYPE_UINT16;
    } else {
      uint32_t* dst = reinterpret_cast<uint32_t*>(a.ptr);
      for (uint32_t i = 0; i < count; ++i) {
        uint32_t v = read_index(i) & 0xFFFFFF;
        dst[i] = key.primitive_restart && v == reset_index ? 0xFFFFFFFFu : v;
      }
    }
    index_buffer = a.buffer;
    index_offset = a.offset;
    host_indexed = true;
  }
  if (!host_count) {
    Skip(kSkipNoIndices);
    return;
  }

  Mark(4);  // vertices (and indices of expanded primitives)
  upload_kind_ = 2;
  // Constants.
  uint32_t dyn_offsets[3];
  // The speed blur: a full-screen blend at the end of the bloom chain (ps D92CA043533999AF),
  // colour = sharp + (blurred - sharp) * c0.x * alpha, c0.x being the amount the game sets per
  // frame (0.1 to 1 in a race, rising with speed and the NOS). With carbon_gpu_motion_blur off
  // c0.x is written as 0 in this draw's copy of the constants: the sharp frame goes through.
  // The chain itself still runs, as the pause screen and in-race cutscenes read it.
  // c0 in the shader is the first slot of the upload: register 0, or float_constant_map[0]
  // when the shader's constants are packed.
  const bool blur_blend = ps && ps->hash == kSpeedBlurBlendPs;
  if (blur_blend) {
    const auto& t = ps->translated;
    uint32_t reg = t.float_constants_compact && !t.float_constant_map.empty() ? t.float_constant_map[0] : 0;
    float amount;
    std::memcpy(&amount, &regs.values[kRegFloatConstants + 1024 + reg * 4], 4);
    ++stats_.blur_draws;
    stats_.blur_min = std::min(stats_.blur_min, amount);
    stats_.blur_max = std::max(stats_.blur_max, amount);
  }
  const bool kill_blur = blur_blend && !REXCVAR_GET(carbon_gpu_motion_blur);
  if (REXCVAR_GET(carbon_gpu_headlight_guard)) {
    HeadlightFrame(regs, vs, ps);
  }
  if (REXCVAR_GET(carbon_gpu_flash_probe)) {
    FlashProbe(regs, vs, ps);
  }
  const bool hold_frame = headlight_guard_.hold && REXCVAR_GET(carbon_gpu_headlight_guard);
  for (uint32_t stage = 0; stage < 2; ++stage) {
    Shader* s = stage == 0 ? vs : ps;
    uint32_t n = s ? s->translated.float_constant_count : 0;
    const std::vector<uint16_t>* map =
        s && s->translated.float_constants_compact ? &s->translated.float_constant_map : nullptr;
    // A packed upload only fits a shader with the same map; a plain one any shader reading fewer.
    const bool same_layout = map ? last_constant_map_[stage] == map
                                 : (!last_constant_map_[stage] && last_constant_count_[stage] >= n);
    // Where this shader keeps the second headlight, in a frame that holds it.
    int hl_slots[3] = {-1, -1, -1};
    if (hold_frame && s) {
      if (stage == 1 && s->hash == kHeadlightPs) {
        hl_slots[0] = 1, hl_slots[1] = 3, hl_slots[2] = 5;
      } else {
        auto it = headlight_slots_.find(s->hash ^ stage);
        if (it != headlight_slots_.end()) {
          hl_slots[0] = it->second.dir, hl_slots[1] = it->second.pos, hl_slots[2] = it->second.up;
        }
      }
    }
    const bool hold_headlight = hl_slots[0] >= 0 || hl_slots[1] >= 0 || hl_slots[2] >= 0;
    const bool edit = (kill_blur && stage == 1) || hold_headlight;
    if (!edit && !float_constants_dirty_[stage] && last_constant_chunk_[stage] == current_chunk_ &&
        same_layout) {
      dyn_offsets[stage] = uint32_t(last_constant_offset_[stage]);
      continue;
    }
    // The descriptor range is 4 KiB, so the allocation can be as small as what the shader reads
    // as long as those 4 KiB stay inside the chunk. Was always 4 KiB: 26-58 MiB per frame in
    // Race Wars for ~3500-6900 draws, most of it never read.
    VkDeviceSize need = AlignUp64(VkDeviceSize(std::max<uint32_t>(n, 1)) * 16, ubo_alignment_);
    VkDeviceSize at = AlignUp64(chunk_offset_, ubo_alignment_);
    if (current_chunk_ == UINT32_MAX || at + 4096 > chunk_size_) need = 4096;
    UploadAllocation a = Upload(need, ubo_alignment_);
    const uint32_t* src_consts = &regs.values[kRegFloatConstants + stage * 1024];
    if (map) {
      uint8_t* out = a.ptr;
      for (uint16_t r : *map) {
        std::memcpy(out, src_consts + uint32_t(r) * 4, 16);
        out += 16;
      }
      ++stats_.const_uploads_packed;
      if (!map->empty()) {
        stats_.const_bytes_saved += (uint64_t(map->back()) + 1 - map->size()) * 16;
      }
    } else if (n) {
      std::memcpy(a.ptr, src_consts, size_t(n) * 16);
      ++stats_.const_uploads_full;
    }
    if (kill_blur && stage == 1) {
      // c0 is the first slot of the upload, packed or not.
      if (n) {
        const float zero = 0.0f;
        std::memcpy(a.ptr, &zero, 4);
      }
    }
    if (hold_headlight) {
      // c<n> is slot n of the upload, packed or not; only x, y and z are the headlight's.
      const uint32_t slots_in_upload = map ? uint32_t(map->size()) : n;
      for (int k = 0; k < 3; ++k) {
        if (hl_slots[k] >= 0 && uint32_t(hl_slots[k]) < slots_in_upload) {
          std::memcpy(a.ptr + size_t(hl_slots[k]) * 16, headlight_guard_.kept[k], 12);
        }
      }
      ++stats_.headlight_edits;
    }
    last_constant_map_[stage] = map;
    dyn_offsets[stage] = uint32_t(a.offset);
    last_constant_offset_[stage] = a.offset;
    last_constant_chunk_[stage] = a.chunk;
    last_constant_count_[stage] = n;
    // An edited copy is not reused by the next draw.
    float_constants_dirty_[stage] = edit;
  }
  {
    UploadAllocation a = Upload(sizeof(DrawConstants), ubo_alignment_);
    const uint8_t* src = reinterpret_cast<const uint8_t*>(&consts);
    constexpr size_t kHead = offsetof(DrawConstants, vfetch);
    std::memcpy(a.ptr, src, kHead);
    // Vertex fetch slots up to the highest one the vertex shader uses.
    uint32_t vfetch_count = 0;
    for (int w = 2; w >= 0; --w) {
      if (uint32_t bits = vs->translated.vfetch_used[w]) {
        vfetch_count = uint32_t(w) * 32 + 32 - uint32_t(__builtin_clz(bits));
        break;
      }
    }
    std::memcpy(a.ptr + kHead, src + kHead, size_t(vfetch_count) * 2 * sizeof(uint32_t));
    // Texture parameters for the fetch constants either shader samples.
    uint32_t tex_mask = 0;
    for (const TextureBinding& b : vs->translated.textures) tex_mask |= 1u << (b.fetch_index & 31);
    if (ps) {
      for (const TextureBinding& b : ps->translated.textures) tex_mask |= 1u << (b.fetch_index & 31);
    }
    while (tex_mask) {
      uint32_t fi = uint32_t(__builtin_ctz(tex_mask));
      tex_mask &= tex_mask - 1;
      for (size_t field : {offsetof(DrawConstants, tex_size), offsetof(DrawConstants, tex_info),
                           offsetof(DrawConstants, tex_uv)}) {
        std::memcpy(a.ptr + field + fi * 16, src + field + fi * 16, 16);
      }
    }
    dyn_offsets[2] = uint32_t(a.offset);
  }

  if (tracing_) {
    REXGPU_WARN(
        "[carbon-gpu] trace: draw prim {:02X} count {} indexed {} vs {:016X} ps {:016X} "
        "tex {}+{} scissor {},{} {}x{} vte {:X} ndc {:.4f},{:.4f} {:.4f},{:.4f}",
        uint32_t(info.primitive_type), info.index_count, info.indexed, vs->hash,
        ps ? ps->hash : 0, key.vs_textures, key.ps_textures, scissor.offset.x, scissor.offset.y,
        scissor.extent.width, scissor.extent.height, consts.vtx[0], consts.ndc_scale[0],
        consts.ndc_scale[1], consts.ndc_offset[0], consts.ndc_offset[1]);
  }
  Mark(5);  // constants
  upload_kind_ = 4;
  // ---- Record ----
  bool same_pass = rendering_;
  if (same_pass) {
    for (uint32_t i = 0; i < 4; ++i) same_pass &= current_pass_.color[i] == pass.color[i];
    same_pass &= current_pass_.depth == pass.depth;
    same_pass &= current_pass_.width == pass.width && current_pass_.height == pass.height;
  }
  if (!same_pass) {
    EndRendering();
    BeginRendering(pass);
  }
  const auto& dfn = vulkan_device_->functions();
  VkCommandBuffer cb = frame().cb;
  if (cmd_.pipeline != pipeline) {
    CmdRecorder::PrefetchFn prefetch = nullptr;
#if defined(__SWITCH__)
    if (nvk_prefetch_ && vk_switch_precargar_pipeline) {
      prefetch = vk_switch_precargar_pipeline;
    }
#endif
    rec_.BindPipeline(cb, pipeline, prefetch);
    cmd_.pipeline = pipeline;
  }
  ++pass_draws_;
  // Contents change: invalidates any earlier resolve that read these targets.
  for (RenderTarget* rt : current_pass_.color) {
    if (rt) rt->write_gen = ++rt_write_counter_;
  }
  if (current_pass_.depth) current_pass_.depth->write_gen = ++rt_write_counter_;
  pass_ps_hash_ = ps ? ps->hash : 0;
  pass_vs_hash_ = vs->hash;
  if (ps_active_[frame_index_]) {
    const uint64_t h = pass_ps_hash_ ? pass_ps_hash_ : 1;  // 1 = depth only
    if (!ps_open_ || h != ps_current_hash_) {
      PsStamp(h);
      ps_open_ = true;
      ps_current_hash_ = h;
      if (const uint32_t n = ps_count_[frame_index_]) {
        ps_stamp_dims_[frame_index_][n - 1] =
            (std::min<uint32_t>(current_pass_.width, 0xFFFF) << 16) |
            std::min<uint32_t>(current_pass_.height, 0xFFFF);
        ps_stamp_big_[frame_index_][n - 1] = current_pass_.depth && current_pass_.width >= 1024;
      }
    }
    if (ps_count_[frame_index_]) ++ps_stamp_draws_[frame_index_][ps_count_[frame_index_] - 1];
  }
  VkPipelineLayout layout = GetPipelineLayout(key.vs_textures, key.ps_textures);
  VkDescriptorSet set0 = upload_chunks_[current_chunk_].set0;
  rec_.BindDescriptorSet(cb, layout, 0, set0, 3, dyn_offsets);
  // Texture sets stay bound while the set layouts they sit under are unchanged.
  if (cmd_.layout != layout) {
    if (cmd_.vs_textures != key.vs_textures) {
      cmd_.set1 = cmd_.set2 = VK_NULL_HANDLE;
    } else if (cmd_.ps_textures != key.ps_textures) {
      cmd_.set2 = VK_NULL_HANDLE;
    }
    cmd_.layout = layout;
    cmd_.vs_textures = key.vs_textures;
    cmd_.ps_textures = key.ps_textures;
  }
  if (vs_set && cmd_.set1 != vs_set) {
    rec_.BindDescriptorSet(cb, layout, 1, vs_set, 0, nullptr);
    cmd_.set1 = vs_set;
  }
  if (ps_set && cmd_.set2 != ps_set) {
    rec_.BindDescriptorSet(cb, layout, 2, ps_set, 0, nullptr);
    cmd_.set2 = ps_set;
  }
  if (!cmd_.viewport_valid || std::memcmp(&cmd_.viewport, &viewport, sizeof(viewport)) != 0) {
    rec_.SetViewport(cb, viewport);
    cmd_.viewport = viewport;
    cmd_.viewport_valid = true;
  }
  if (!cmd_.scissor_valid || std::memcmp(&cmd_.scissor, &scissor, sizeof(scissor)) != 0) {
    rec_.SetScissor(cb, scissor);
    cmd_.scissor = scissor;
    cmd_.scissor_valid = true;
  }
  {
    float scale = 0.0f, offset = 0.0f;
    if (key.depth_bias) {
      bool front = mode.poly_offset_front_enable;
      scale = regs.GetFloat(front ? XE_GPU_REG_PA_SU_POLY_OFFSET_FRONT_SCALE
                                  : XE_GPU_REG_PA_SU_POLY_OFFSET_BACK_SCALE);
      offset = regs.GetFloat(front ? XE_GPU_REG_PA_SU_POLY_OFFSET_FRONT_OFFSET
                                   : XE_GPU_REG_PA_SU_POLY_OFFSET_BACK_OFFSET);
      scale *= xenos::kPolygonOffsetScaleSubpixelUnit;
      offset *= float(1 << 24);
    }
    if (!cmd_.depth_bias_valid || cmd_.depth_bias[0] != offset || cmd_.depth_bias[1] != scale) {
      rec_.SetDepthBias(cb, offset, 0.0f, scale);
      cmd_.depth_bias[0] = offset;
      cmd_.depth_bias[1] = scale;
      cmd_.depth_bias_valid = true;
    }
  }
  {
    float blend[4] = {regs.GetFloat(XE_GPU_REG_RB_BLEND_RED), regs.GetFloat(XE_GPU_REG_RB_BLEND_GREEN),
                      regs.GetFloat(XE_GPU_REG_RB_BLEND_BLUE), regs.GetFloat(XE_GPU_REG_RB_BLEND_ALPHA)};
    if (!cmd_.blend_valid || std::memcmp(cmd_.blend, blend, sizeof(blend)) != 0) {
      rec_.SetBlendConstants(cb, blend);
      std::memcpy(cmd_.blend, blend, sizeof(blend));
      cmd_.blend_valid = true;
    }
  }
  if (pass.depth) {
    auto ref = regs.Get<reg::RB_STENCILREFMASK>();
    reg::RB_STENCILREFMASK ref_bf;
    ref_bf.value = regs[XE_GPU_REG_RB_STENCILREFMASK_BF];
    if (!depth_control.backface_enable) ref_bf = ref;
    uint32_t st[6] = {ref.stencilref,       ref_bf.stencilref,       ref.stencilmask,
                      ref_bf.stencilmask,   ref.stencilwritemask,    ref_bf.stencilwritemask};
    if (!cmd_.stencil_valid || std::memcmp(cmd_.stencil, st, sizeof(st)) != 0) {
      rec_.SetStencil(cb, st);
      std::memcpy(cmd_.stencil, st, sizeof(st));
      cmd_.stencil_valid = true;
    }
  }
  if (host_indexed) {
    if (cmd_.index_buffer != index_buffer || cmd_.index_offset != index_offset ||
        cmd_.index_type != index_type) {
      rec_.BindIndexBuffer(cb, index_buffer, index_offset, index_type);
      cmd_.index_buffer = index_buffer;
      cmd_.index_offset = index_offset;
      cmd_.index_type = index_type;
    }
    rec_.DrawIndexed(cb, host_count);
  } else {
    rec_.Draw(cb, host_count);
  }
  Mark(6);  // Vulkan recording
}

// ---------------------------------------------------------------------------
// Presentation
// ---------------------------------------------------------------------------

bool Renderer::CreatePresentPipeline() {
  const auto& dfn = vulkan_device_->functions();
  static const char* kVs = R"(#version 450
void main() {
  vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";
  static const char* kPs = R"(#version 450
layout(set = 0, binding = 0) uniform sampler2D xe_source;
layout(std430, set = 0, binding = 1) readonly buffer XeGamma { uint table[256]; } xe_gamma;
layout(push_constant) uniform XePresent { vec2 scale; uint use_gamma; uint swap_rb; uint aa; } xe_p;
layout(location = 0) out vec4 xe_out;
float xe_luma(vec2 uv) { return dot(texture(xe_source, uv).rgb, vec3(0.299, 0.587, 0.114)); }
// Edge smoothing on the finished frame (carbon_gpu_antialiasing): find where the brightness
// jumps, tell a horizontal edge from a vertical one, walk a few texels along it to see how far
// this pixel is from its end, and shift the sample across the edge by that much (bilinear: a
// blend with the neighbour). Flat areas cost five reads and are left alone.
vec4 xe_smooth(vec2 uv, vec2 t) {
  vec4 cM = texture(xe_source, uv);
  float lM = dot(cM.rgb, vec3(0.299, 0.587, 0.114));
  float lN = xe_luma(uv + vec2(0.0, -t.y)), lS = xe_luma(uv + vec2(0.0, t.y));
  float lW = xe_luma(uv + vec2(-t.x, 0.0)), lE = xe_luma(uv + vec2(t.x, 0.0));
  float lo = min(lM, min(min(lN, lS), min(lW, lE)));
  float hi = max(lM, max(max(lN, lS), max(lW, lE)));
  float range = hi - lo;
  if (range < max(0.03, hi * 0.125)) return cM;
  float lNW = xe_luma(uv - t), lSE = xe_luma(uv + t);
  float lNE = xe_luma(uv + vec2(t.x, -t.y)), lSW = xe_luma(uv + vec2(-t.x, t.y));
  float across_h = abs(lNW + lNE - 2.0 * lN) + 2.0 * abs(lW + lE - 2.0 * lM) + abs(lSW + lSE - 2.0 * lS);
  float across_v = abs(lNW + lSW - 2.0 * lW) + 2.0 * abs(lN + lS - 2.0 * lM) + abs(lNE + lSE - 2.0 * lE);
  bool horizontal = across_h >= across_v;
  float l1 = horizontal ? lN : lW, l2 = horizontal ? lS : lE;
  vec2 across = horizontal ? vec2(0.0, t.y) : vec2(t.x, 0.0);
  vec2 along = horizontal ? vec2(t.x, 0.0) : vec2(0.0, t.y);
  float g1 = abs(l1 - lM), g2 = abs(l2 - lM);
  float lOther = g1 >= g2 ? l1 : l2;
  if (g1 >= g2) across = -across;
  float lEdge = 0.5 * (lM + lOther);
  float limit = 0.25 * max(g1, g2);
  vec2 onEdge = uv + across * 0.5;
  vec2 p1 = onEdge - along, p2 = onEdge + along;
  float d1 = 1.0, d2 = 1.0, e1 = 0.0, e2 = 0.0;
  bool end1 = false, end2 = false;
  for (int i = 0; i < 8; ++i) {
    float stride = i < 2 ? 1.0 : 2.0;
    if (!end1) { e1 = xe_luma(p1) - lEdge; end1 = abs(e1) >= limit; if (!end1) { p1 -= along * stride; d1 += stride; } }
    if (!end2) { e2 = xe_luma(p2) - lEdge; end2 = abs(e2) >= limit; if (!end2) { p2 += along * stride; d2 += stride; } }
    if (end1 && end2) break;
  }
  bool nearer1 = d1 < d2;
  float dist = min(d1, d2);
  bool turns = ((nearer1 ? e1 : e2) < 0.0) != (lM - lEdge < 0.0);
  float shift = turns ? 0.5 - dist / (d1 + d2) : 0.0;
  float avg = (2.0 * (lN + lS + lW + lE) + lNW + lNE + lSW + lSE) / 12.0;
  float sub = clamp(abs(avg - lM) / range, 0.0, 1.0);
  sub = sub * sub * (3.0 - 2.0 * sub);
  shift = max(shift, sub * sub * 0.75);
  return texture(xe_source, uv + across * shift);
}
void main() {
  vec2 uv = gl_FragCoord.xy * xe_p.scale;
  vec4 c = xe_p.aa != 0u ? xe_smooth(uv, xe_p.scale) : texture(xe_source, uv);
  if (xe_p.swap_rb != 0u) c = c.bgra;
  if (xe_p.use_gamma != 0u) {
    uvec3 i = uvec3(clamp(c.rgb, 0.0, 1.0) * 255.0 + 0.5);
    uint r = xe_gamma.table[i.r], g = xe_gamma.table[i.g], b = xe_gamma.table[i.b];
    c.rgb = vec3(float((r >> 20) & 1023u), float((g >> 10) & 1023u), float(b & 1023u)) / 1023.0;
  }
  xe_out = vec4(c.rgb, 1.0);
}
)";
  VkShaderModule vs = CreateModuleFromGlsl(kVs, true, "present VS");
  VkShaderModule ps = CreateModuleFromGlsl(kPs, false, "present PS");
  if (!vs || !ps) {
    return false;
  }
  VkDescriptorSetLayoutBinding b[2] = {};
  b[0].binding = 0;
  b[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  b[0].descriptorCount = 1;
  b[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  b[1].binding = 1;
  b[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  b[1].descriptorCount = 1;
  b[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  VkDescriptorSetLayoutCreateInfo lci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  lci.bindingCount = 2;
  lci.pBindings = b;
  dfn.vkCreateDescriptorSetLayout(vk_device_, &lci, nullptr, &present_set_layout_);
  VkPushConstantRange pc = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, 20};
  VkPipelineLayoutCreateInfo plci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  plci.setLayoutCount = 1;
  plci.pSetLayouts = &present_set_layout_;
  plci.pushConstantRangeCount = 1;
  plci.pPushConstantRanges = &pc;
  dfn.vkCreatePipelineLayout(vk_device_, &plci, nullptr, &present_pipeline_layout_);

  VkPipelineShaderStageCreateInfo stages[2] = {};
  stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
               VK_SHADER_STAGE_VERTEX_BIT, vs, "main", nullptr};
  stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
               VK_SHADER_STAGE_FRAGMENT_BIT, ps, "main", nullptr};
  VkPipelineVertexInputStateCreateInfo vi = {
      VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo ia = {
      VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  vp.viewportCount = 1;
  vp.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo rs = {
      VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  rs.polygonMode = VK_POLYGON_MODE_FILL;
  rs.cullMode = VK_CULL_MODE_NONE;
  rs.lineWidth = 1.0f;
  VkPipelineMultisampleStateCreateInfo ms = {
      VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineColorBlendAttachmentState att = {};
  att.colorWriteMask = 0xF;
  VkPipelineColorBlendStateCreateInfo cbs = {
      VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  cbs.attachmentCount = 1;
  cbs.pAttachments = &att;
  VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dy = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dy.dynamicStateCount = 2;
  dy.pDynamicStates = dyn;
  VkFormat out_format = rex::ui::vulkan::VulkanPresenter::kGuestOutputFormat;
  VkPipelineRenderingCreateInfo rendering = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
  rendering.colorAttachmentCount = 1;
  rendering.pColorAttachmentFormats = &out_format;
  VkGraphicsPipelineCreateInfo ci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  ci.pNext = &rendering;
  ci.stageCount = 2;
  ci.pStages = stages;
  ci.pVertexInputState = &vi;
  ci.pInputAssemblyState = &ia;
  ci.pViewportState = &vp;
  ci.pRasterizationState = &rs;
  ci.pMultisampleState = &ms;
  ci.pColorBlendState = &cbs;
  ci.pDynamicState = &dy;
  ci.layout = present_pipeline_layout_;
  if (dfn.vkCreateGraphicsPipelines(vk_device_, VK_NULL_HANDLE, 1, &ci, nullptr,
                                    &present_pipeline_) != VK_SUCCESS) {
    return false;
  }

  // Gamma tables, one per frame slot.
  VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  bci.size = 1024 * kFramesInFlight;
  bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
  VmaAllocationCreateInfo aci = {};
  aci.usage = VMA_MEMORY_USAGE_AUTO;
  aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
              VMA_ALLOCATION_CREATE_MAPPED_BIT;
  VmaAllocationInfo info = {};
  if (vmaCreateBuffer(allocator_, &bci, &aci, &gamma_buffer_, &gamma_allocation_, &info) !=
      VK_SUCCESS) {
    return false;
  }
  gamma_mapped_ = static_cast<uint32_t*>(info.pMappedData);

  VkSamplerCreateInfo sci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  sci.magFilter = VK_FILTER_LINEAR;
  sci.minFilter = VK_FILTER_LINEAR;
  sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sci.maxLod = 0.0f;
  dfn.vkCreateSampler(vk_device_, &sci, nullptr, &linear_sampler_);
  return true;
}

void Renderer::RecordPresent(VkCommandBuffer cb, VkImageView source, uint32_t source_width,
                             uint32_t source_height, float source_scale, VkImage dest, VkImageView dest_view,
                             uint32_t width, uint32_t height, bool dest_written_before, bool swap_rb) {
  const auto& dfn = vulkan_device_->functions();
  VkImageLayout dest_layout = dest_written_before
                                  ? rex::ui::vulkan::VulkanPresenter::kGuestOutputInternalLayout
                                  : VK_IMAGE_LAYOUT_UNDEFINED;
  TransitionImage(cb, dest, VK_IMAGE_ASPECT_COLOR_BIT, dest_layout,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
  VkRenderingAttachmentInfo att = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  att.imageView = dest_view;
  att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  att.loadOp = source ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_CLEAR;
  att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  att.clearValue.color = {{0.0f, 0.0f, 0.0f, 1.0f}};
  VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
  ri.renderArea = {{0, 0}, {width, height}};
  ri.layerCount = 1;
  ri.colorAttachmentCount = 1;
  ri.pColorAttachments = &att;
  rec_.BeginRendering(cb, ri);
  if (source) {
    VkDescriptorSet set = AllocateDescriptorSet(present_set_layout_);
    VkDescriptorImageInfo ii = {linear_sampler_, source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorBufferInfo bi = {gamma_buffer_, VkDeviceSize(frame_index_) * 1024, 1024};
    VkWriteDescriptorSet w[2] = {};
    w[0].sType = w[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w[0].dstSet = w[1].dstSet = set;
    w[0].dstBinding = 0;
    w[0].descriptorCount = 1;
    w[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w[0].pImageInfo = &ii;
    w[1].dstBinding = 1;
    w[1].descriptorCount = 1;
    w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w[1].pBufferInfo = &bi;
    dfn.vkUpdateDescriptorSets(vk_device_, 2, w, 0, nullptr);
    rec_.BindPipeline(cb, present_pipeline_, nullptr);
    rec_.BindDescriptorSet(cb, present_pipeline_layout_, 0, set, 0, nullptr);
    struct {
      float scale[2];
      uint32_t use_gamma;
      uint32_t swap_rb;
      uint32_t aa;
    } pc = {{1.0f / float(source_width), 1.0f / float(source_height)}, 1, swap_rb ? 1u : 0u,
            REXCVAR_GET(carbon_gpu_antialiasing) ? 1u : 0u};
    static int logged_aa = -1;
    if (int(pc.aa) != logged_aa) {
      logged_aa = int(pc.aa);
      REXGPU_INFO("[carbon-gpu] anti-aliasing {}", pc.aa ? "on (edge smoothing in the present pass)" : "off");
    }
    // The guest output may be smaller than the source image (padded resolves).
    pc.scale[0] = source_scale / float(source_width);
    pc.scale[1] = source_scale / float(source_height);
    rec_.PushConstants(cb, present_pipeline_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 20, &pc);
    VkViewport vp = {0.0f, 0.0f, float(width), float(height), 0.0f, 1.0f};
    VkRect2D sc = {{0, 0}, {width, height}};
    rec_.SetViewport(cb, vp);
    rec_.SetScissor(cb, sc);
    rec_.Draw(cb, 3);
  }
  rec_.EndRendering(cb);
  TransitionImage(cb, dest, VK_IMAGE_ASPECT_COLOR_BIT, dest_layout,
                  rex::ui::vulkan::VulkanPresenter::kGuestOutputInternalLayout);
}

void Renderer::Swap(const RegisterFile& regs, uint32_t frontbuffer_ptr, uint32_t width,
                    uint32_t height, const GammaRamp& gamma) {
  if (g_paused.load(std::memory_order_acquire)) {
    SavePipelineCacheIfDue(0.0);
  }
  while (g_paused.load(std::memory_order_acquire)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    cap_next_ = 0.0;
  }
  // Re-read fps_cap_ each frame so runtime cvar changes take effect immediately.
  {
    const int32_t cap = REXCVAR_GET(carbon_gpu_fps_cap);
    if (cap != fps_cap_) {
      REXGPU_INFO("[carbon-gpu] fps cap {} -> {}", fps_cap_, cap);
      cap_next_ = 0.0;
    }
    fps_cap_ = cap;
  }
  skip_redundant_resolves_ = REXCVAR_GET(carbon_gpu_skip_redundant_resolves);

#if defined(__ANDROID__)
  // Lazy ADPF init: called on the rendering thread so gettid() gives the
  // right TID.  Must happen after the first fps_cap_ read above.
  if (!adpf_init_tried_) {
    adpf_init_tried_ = true;
    InitAdpf();
  }
  const double adpf_work_start = NowSeconds();
#endif

  struct Timer {
    double& total;
    double start = NowSeconds();
    ~Timer() { total += NowSeconds() - start; }
  } swap_timer{stats_.swap_s};
  if (!BeginFrame()) {
    return;
  }
  EndRendering();
  std::memcpy(gamma_mapped_ + frame_index_ * 256, gamma.table, 1024);
  if (frame_number_ % 600 == 0) {
    REXGPU_WARN("[carbon-gpu] gamma table[64]={:08X} [128]={:08X} [255]={:08X} dirty {} pwl_dirty {}",
                gamma.table[64], gamma.table[128], gamma.table[255], gamma.table_dirty,
                gamma.pwl_dirty);
  }

  rex::system::X_VIDEO_MODE video_mode;
  rex::kernel::xboxkrnl::VdQueryVideoMode(&video_mode);
  uint32_t display_w = std::max(uint32_t(1), uint32_t(video_mode.display_width));
  uint32_t display_h = std::max(uint32_t(1), uint32_t(video_mode.display_height));

  // The front buffer is normally the destination of the last resolve.
  Texture* front = FindResolvedTexture(frontbuffer_ptr & 0x1FFFFFFF, width, height);
  if (front && front->has_unsampled) {
    for (ResolveSig& s : front->resolve_sigs) s.sampled = true;
    front->has_unsampled = false;
  }
  if (!front) {
    // Not resolved this way: try the guest texture in memory.
    GuestTexture g;
    g.base_address = frontbuffer_ptr & 0x1FFFF000;
    g.width = std::max<uint32_t>(width, 1);
    g.height = std::max<uint32_t>(height, 1);
    g.pitch_texels = AlignUp(g.width, 32);
    g.format = xenos::TextureFormat::k_8_8_8_8;
    g.endian = xenos::Endian::k8in32;
    g.tiled = true;
    if (g.base_address) {
      front = GetTexture(g, true);
    }
  }
  VkImageView source_view = VK_NULL_HANDLE;
  uint32_t source_w = width ? width : 1280, source_h = height ? height : 720;
  if (front) {
    TransitionImage(frame().cb, front->image, VK_IMAGE_ASPECT_COLOR_BIT, front->layout,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    source_view = GetTextureView(*front, kSwizzleRgba, false,
                                 VK_IMAGE_VIEW_TYPE_2D);
    source_w = front->width;
    source_h = front->height;
  }
  const float source_scale = front ? front->res_scale : 1.0f;
  uint32_t out_w = width ? width : (front ? front->guest.width : source_w);
  uint32_t out_h = height ? height : (front ? front->guest.height : source_h);

  // Frame dump (debugging): copy the front buffer to a readback buffer.
  VkBuffer dump_buffer = VK_NULL_HANDLE;
  VmaAllocation dump_allocation = VK_NULL_HANDLE;
  void* dump_mapped = nullptr;
  uint32_t dump_frame_slot = frame_index_;
  uint64_t dump_number = frame_number_;
  int32_t dump_interval = REXCVAR_GET(carbon_gpu_dump_frame_interval);
  if (front && dump_interval > 0 && frame_number_ % uint64_t(dump_interval) == 0 &&
      front->format.host_format == VK_FORMAT_R8G8B8A8_UNORM) {
    VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = VkDeviceSize(front->width) * front->height * 4;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo aci = {};
    aci.usage = VMA_MEMORY_USAGE_AUTO;
    aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo ai;
    if (vmaCreateBuffer(allocator_, &bci, &aci, &dump_buffer, &dump_allocation, &ai) ==
        VK_SUCCESS) {
      dump_mapped = ai.pMappedData;
      VkCommandBuffer cb = frame().cb;
      TransitionImage(cb, front->image, VK_IMAGE_ASPECT_COLOR_BIT, front->layout,
                      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      VkBufferImageCopy region = {};
      region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      region.imageExtent = {front->width, front->height, 1};
      rec_.CopyImageToBuffer(cb, front->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dump_buffer, 1,
                             &region);
      TransitionImage(cb, front->image, VK_IMAGE_ASPECT_COLOR_BIT, front->layout,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
  }

  bool submitted = false;
  const double present_start = NowSeconds();
  if (presenter_) {
    presenter_->RefreshGuestOutput(
        out_w, out_h, display_w, display_h,
        [&](rex::ui::Presenter::GuestOutputRefreshContext& context) -> bool {
          auto& vk_context =
              static_cast<rex::ui::vulkan::VulkanPresenter::VulkanGuestOutputRefreshContext&>(
                  context);
          context.SetIs8bpc(true);
          EndFrame(true, [&](VkCommandBuffer cb) {
            RecordPresent(cb, source_view, source_w, source_h, source_scale, vk_context.image(),
                          vk_context.image_view(), out_w, out_h,
                          vk_context.image_ever_written_previously(), front && front->resolved_swap_rb);
          });
          submitted = true;
          return true;
        });
  }
  if (!submitted) {
    EndFrame(false, nullptr);
  }
  stats_.present_s += NowSeconds() - present_start;
  if (dump_buffer) {
    const auto& dfn = vulkan_device_->functions();
    dfn.vkWaitForFences(vk_device_, 1, &frames_[dump_frame_slot].fence, VK_TRUE, UINT64_MAX);
    vmaInvalidateAllocation(allocator_, dump_allocation, 0, VK_WHOLE_SIZE);
    WriteBmp(fmt::format("carbon_frames/frame_{:06}.bmp", dump_number),
             static_cast<const uint8_t*>(dump_mapped), front->width, front->height,
             front->resolved_swap_rb);
    vmaDestroyBuffer(allocator_, dump_buffer, dump_allocation);
  }

#if defined(__ANDROID__)
  // Report actual work duration to ADPF *before* the fps cap sleep, so the
  // scheduler sees the real cost, not the artificial idle.
  if (adpf_session_ && adpf_report_fn_ && adpf_update_fn_) {
    const int64_t actual_ns = std::max(int64_t(1'000'000LL),
        int64_t((NowSeconds() - adpf_work_start) * 1e9));
    adpf_report_fn_(adpf_session_, actual_ns);
    if (fps_cap_ != adpf_last_cap_) {
      adpf_last_cap_ = fps_cap_;
      const int64_t target_ns = fps_cap_ > 0
          ? int64_t(1e9 / fps_cap_) : int64_t(16'666'667LL);
      adpf_update_fn_(adpf_session_, target_ns);
    }
  }
#endif

#if defined(__SWITCH__)
  // Game frame for the SDK's Switch profiler and the console overlays
  // (SaltyNX / Status Monitor read their FPS from this counter).
  RexSwitchPerfCount(0);
#endif

  // Frame rate cap: hold the command thread so the guest sees steady pacing and
  // the SoC is not driven faster than needed.
  if (fps_cap_ > 0) {
    const double period = 1.0 / double(fps_cap_);
    double t = NowSeconds();
    // Behind schedule (a slow frame): start over from now without waiting. It used to restart
    // from now and then add a full period, so every frame slower than two periods slept 33 ms
    // more (Race Wars: 25-35 ms of 'swap' per frame), and at 15-20 fps one frame in four did.
    if (cap_next_ == 0.0 || t - cap_next_ > period * 2.0) {
      cap_next_ = t;
    } else {
      cap_next_ += period;
    }
    if (t < cap_next_) {
      std::this_thread::sleep_for(std::chrono::duration<double>(cap_next_ - t));
      stats_.cap_sleep_s += NowSeconds() - t;
    }
  }

  // Statistics.
  ++stats_frames_;
  double now = NowSeconds();
  if (overlay_last_swap_ > 0.0 && (now - overlay_last_swap_) * 1000.0 > 25.0 &&
      REXCVAR_GET(carbon_gpu_stats) &&
      (spike_reports_ < 6 || (now - overlay_last_swap_) * 1000.0 > 100.0)) {
    // Up to 6 slow frames per stats window, and every hitch over 100 ms (the freeze when the player
    // takes control was never in the first 6).
    ++spike_reports_;
    REXGPU_INFO(
        "[carbon-gpu] {} {:.1f} ms: draws {:.1f} ms, texture uploads {} ({:.1f} ms), "
        "pipelines built inline {}, cp idle {:.1f} ms, cp WAIT_REG_MEM {:.1f} ms",
        (now - overlay_last_swap_) * 1000.0 > 100.0 ? "HITCH" : "slow frame",
        (now - overlay_last_swap_) * 1000.0, frame_draw_s_ * 1000.0, frame_textures_,
        frame_texture_s_ * 1000.0, frame_pipeline_builds_, frame_idle_s_ * 1000.0,
        frame_wait_s_ * 1000.0);
  }
  frame_idle_s_ = frame_wait_s_ = frame_texture_s_ = frame_draw_s_ = 0;
  frame_textures_ = frame_pipeline_builds_ = 0;
  if (overlay_last_swap_ > 0.0) {
    double dt_ms = (now - overlay_last_swap_) * 1000.0;
    stats_.worst_ms = std::max(stats_.worst_ms, dt_ms);
    frame_ms_hist_.push_back(float(dt_ms));
    stats_.slow25 += dt_ms > 25.0;
    stats_.slow34 += dt_ms > 34.0;
    stats_.slow50 += dt_ms > 50.0;
    overlay_worst_ms_ = std::max(overlay_worst_ms_, (now - overlay_last_swap_) * 1000.0);
  } else {
    overlay_start_ = now;
  }
  overlay_last_swap_ = now;
  ++overlay_frames_;
  if (now - overlay_start_ >= 0.5) {
#if defined(__ANDROID__)
    double secs = now - overlay_start_;
    rex_gpu_report_fps(float(overlay_frames_ / secs), float(secs * 1000.0 / overlay_frames_),
                       float(overlay_worst_ms_));
#endif
    overlay_start_ = now;
    overlay_frames_ = 0;
    overlay_worst_ms_ = 0.0;
  }
  if (now - stats_start_ >= 5.0) {
    if (REXCVAR_GET(carbon_gpu_stats)) {
      double secs = now - stats_start_;
      double f = double(std::max<uint64_t>(stats_frames_, 1));
      REXGPU_INFO(
          "[carbon-gpu] {:.1f} fps | per frame: draws {:.0f} (skipped {:.0f}), passes {:.1f}, "
          "resolves {:.1f}, upload {:.2f} MiB, vertex copy {:.2f} MiB (arena {:.0f}/chunk {:.0f} fetches) | "
          "new: pipelines {}, shaders {}, textures {} | mem: tex {} MiB, rt {} MiB, arena {} MiB, evicted {}",
          f / secs, stats_.draws / f, stats_.draws_skipped / f, stats_.passes / f,
          stats_.resolves / f, double(stats_.upload_bytes) / f / (1024.0 * 1024.0),
          double(stats_.arena_bytes) / f / (1024.0 * 1024.0), stats_.arena_draws / f,
          stats_.chunk_vertex_draws / f, stats_.pipelines_created, stats_.shaders_compiled,
          stats_.textures_uploaded, texture_bytes_ >> 20, render_target_bytes_ >> 20,
          arena_used_ >> 20, stats_.evicted);
#if defined(__SWITCH__)
      // Host heap (malloc): guest backing, Mesa, GPU memory and thread stacks all come out of it.
      static double last_heap_log = 0.0;
      if (now - last_heap_log >= 60.0) {
        last_heap_log = now;
        struct mallinfo mi = mallinfo();
        REXGPU_INFO("[carbon-gpu] host heap: {} MiB taken, {} MiB of it free, {} MiB in use",
                    size_t(mi.arena) >> 20, size_t(mi.fordblks) >> 20, size_t(mi.uordblks) >> 20);
      }
#endif
    }
    if (REXCVAR_GET(carbon_gpu_stats) && stats_.draws_skipped) {
      static const char* kNames[kSkipReasonCount] = {
          "no-vs", "edram-mode", "ps-failed", "memexport", "primitive", "no-pitch", "no-output",
          "modules", "cull-all", "pipeline", "scissor", "vertices", "no-indices"};
      std::string reasons;
      double frames = double(std::max<uint64_t>(stats_frames_, 1));
      for (uint32_t i = 0; i < kSkipReasonCount; ++i) {
        if (stats_.skip[i]) {
          reasons += fmt::format(" {}={:.1f}", kNames[i], stats_.skip[i] / frames);
        }
      }
      REXGPU_INFO("[carbon-gpu] skipped per frame:{}", reasons);
    }
    if (REXCVAR_GET(carbon_gpu_stats)) {
      double frames = double(std::max<uint64_t>(stats_frames_, 1));
      REXGPU_INFO(
          "[carbon-gpu] pacing(dbg mode {}): avg {:.1f} ms, worst {:.0f} ms, frames >25ms {} >34ms {} >50ms {} | "
          "per frame ms: draw {:.2f}, resolve {:.2f}, swap {:.2f}, gpu fence wait {:.2f}",
          debug_mode_, (now - stats_start_) * 1000.0 / frames, stats_.worst_ms, stats_.slow25, stats_.slow34,
          stats_.slow50, stats_.draw_s * 1000.0 / frames, stats_.resolve_s * 1000.0 / frames,
          stats_.swap_s * 1000.0 / frames, stats_.fence_s * 1000.0 / frames);
      REXGPU_INFO(
          "[carbon-gpu] float constants per frame: {:.0f} packed uploads, {:.0f} full (relative "
          "addressing), {:.2f} MiB saved by packing",
          stats_.const_uploads_packed / frames, stats_.const_uploads_full / frames,
          double(stats_.const_bytes_saved) / frames / (1024.0 * 1024.0));
      REXGPU_INFO("[carbon-gpu] texture binds per frame: {:.0f} reused, {:.0f} carried from an "
                  "earlier frame, {:.0f} built",
                  stats_.tex_binds_reused / frames, stats_.tex_binds_carried / frames,
                  stats_.tex_binds_built / frames);
      REXGPU_INFO("[carbon-gpu] texture binds not carried per frame: no entry {:.0f}, generation "
                  "{:.0f} ({} bumps in the interval), not kept {:.0f}, other constants {:.0f}, "
                  "resolved lookup {:.0f}, layout {:.0f}, same frame {:.0f}",
                  stats_.carry_miss[0] / frames, stats_.carry_miss[1] / frames,
                  stats_.bind_gen_bumps, stats_.carry_miss[2] / frames,
                  stats_.carry_miss[3] / frames, stats_.carry_miss[4] / frames,
                  stats_.carry_miss[5] / frames, stats_.carry_miss[6] / frames);
      REXGPU_INFO("[carbon-gpu] binds with no entry that match the previous frame except fetch "
                  "dword: 0 {:.0f}, 1 {:.0f}, 2 {:.0f}, 3 {:.0f}, 4 {:.0f}, 5 {:.0f}",
                  stats_.carry_diag[0] / frames, stats_.carry_diag[1] / frames,
                  stats_.carry_diag[2] / frames, stats_.carry_diag[3] / frames,
                  stats_.carry_diag[4] / frames, stats_.carry_diag[5] / frames);
      {
        const double mib = 1.0 / frames / (1024.0 * 1024.0);
        REXGPU_INFO("[carbon-gpu] hashed MiB per frame: vertex pages {:.2f} full + {:.2f} sparse, "
                    "changing vertex pages {:.2f}, uploaded vertex buffers {:.2f}, textures {:.2f}",
                    stats_.hash_bytes[0] * mib, stats_.hash_bytes[1] * mib, stats_.hash_bytes[2] * mib,
                    stats_.hash_bytes[3] * mib, stats_.hash_bytes[4] * mib);
      }
      if (REXCVAR_GET(carbon_gpu_draw_profile)) {
        const double ms = 1000.0 / frames;
        const double mib = 1.0 / frames / (1024.0 * 1024.0);
        REXGPU_INFO(
            "[carbon-gpu] draw cpu per frame ms: state {:.2f}, shaders+pipeline {:.2f}, textures {:.2f}, "
            "indices {:.2f}, vertices {:.2f}, constants {:.2f}, record {:.2f} | upload MiB per frame: "
            "vertices {:.2f}, indices {:.2f}, constants {:.2f}, textures {:.2f}, other {:.2f} | swap ms: "
            "end+submit {:.2f}, presenter (incl. submit) {:.2f}, fps cap sleep {:.2f}",
            stats_.phase_s[0] * ms, stats_.phase_s[1] * ms, stats_.phase_s[2] * ms, stats_.phase_s[3] * ms,
            stats_.phase_s[4] * ms, stats_.phase_s[5] * ms, stats_.phase_s[6] * ms,
            stats_.upload_kind_bytes[0] * mib, stats_.upload_kind_bytes[1] * mib,
            stats_.upload_kind_bytes[2] * mib, stats_.upload_kind_bytes[3] * mib,
            stats_.upload_kind_bytes[4] * mib, stats_.submit_s * ms, stats_.present_s * ms, stats_.cap_sleep_s * ms);
      }
      if (rec_.threaded()) {
        const CmdRecorder::Stats r = rec_.TakeStats();
        REXGPU_INFO("[carbon-gpu] recorder thread per frame: busy {:.2f} ms, {:.0f} records, {:.1f} wakes | "
                    "command thread waited for it {:.2f} ms",
                    r.busy_s * 1000.0 / frames, double(r.records) / frames, double(r.wakes) / frames,
                    r.drain_wait_s * 1000.0 / frames);
      }
      if (ps_frames_) {
        std::vector<std::pair<uint64_t, PsTime>> top(ps_time_.begin(), ps_time_.end());
        std::sort(top.begin(), top.end(),
                  [](const auto& a, const auto& b) { return a.second.seconds > b.second.seconds; });
        double total = 0;
        for (const auto& kv : top) total += kv.second.seconds;
        std::string list;
        for (size_t i = 0; i < top.size() && i < 12; ++i) {
          list += fmt::format(" [{:016X} {:.2f} ms {:.0f} draws]", top[i].first,
                              top[i].second.seconds * 1000.0 / ps_frames_,
                              double(top[i].second.draws) / ps_frames_);
        }
        REXGPU_INFO("[carbon-gpu] big scene passes by pixel shader ({} frames sampled, {:.2f} ms "
                    "per frame in all, {} shaders):{}",
                    ps_frames_, total * 1000.0 / ps_frames_, top.size(), list);
        std::vector<std::pair<std::pair<uint64_t, uint32_t>, PsTime>> other(
            ps_time_other_.begin(), ps_time_other_.end());
        std::sort(other.begin(), other.end(),
                  [](const auto& a, const auto& b) { return a.second.seconds > b.second.seconds; });
        double other_total = 0;
        for (const auto& kv : other) other_total += kv.second.seconds;
        std::string other_list;
        for (size_t i = 0; i < other.size() && i < 16; ++i) {
          other_list += fmt::format(" [{:016X} {}x{} {:.2f} ms {:.1f} draws]", other[i].first.first,
                                    other[i].first.second >> 16, other[i].first.second & 0xFFFF,
                                    other[i].second.seconds * 1000.0 / ps_frames_,
                                    double(other[i].second.draws) / ps_frames_);
        }
        REXGPU_INFO("[carbon-gpu] other passes by pixel shader and pass size ({:.2f} ms per frame "
                    "in all, {} entries):{}",
                    other_total * 1000.0 / ps_frames_, other.size(), other_list);
        ps_time_.clear();
        ps_time_other_.clear();
        ps_frames_ = 0;
      }
      if (stats_.gpu_frames) {
        std::vector<const PassAgg*> top;
        for (auto& kv : pass_agg_) top.push_back(&kv.second);
        std::sort(top.begin(), top.end(),
                  [](const PassAgg* a, const PassAgg* b) { return a->seconds > b->seconds; });
        double gf = double(stats_.gpu_frames);
        for (size_t i = 0; i < top.size() && i < 8; ++i) {
          const PassAgg& a = *top[i];
          REXGPU_INFO(
              "[carbon-gpu]   pass type {}x{} fmt {} colors {} depth {}: {:.2f} passes/frame, "
              "{:.1f} draws/frame, {:.2f} ms/frame ({:.3f} ms each) ps {:016X} vs {:016X}",
              a.info.width, a.info.height, a.info.format, a.info.colors, a.info.depth,
              a.count / gf, a.draws / gf, a.seconds * 1000.0 / gf, a.seconds * 1000.0 / a.count,
              a.info.ps_hash, a.info.vs_hash);
          if (a.info.depth && a.last_frame.size() > 1) {
            std::string list;
            for (const StampInfo& p : a.last_frame) {
              list += fmt::format(" [{},{}-{},{} {} draws {:.2f} ms edram color {} depth {}]",
                                  p.box[0], p.box[1], p.box[2], p.box[3], p.draws, p.ms,
                                  p.color_id, p.depth_id);
            }
            REXGPU_INFO("[carbon-gpu]     its passes in the last frame (scissor union):{}", list);
          }
        }
        pass_agg_.clear();
        double g = double(stats_.gpu_frames);
        {
          auto pct = [](std::vector<float>& v, double p) {
            if (v.empty()) return 0.0f;
            size_t k = std::min(v.size() - 1, size_t(p * double(v.size())));
            std::nth_element(v.begin(), v.begin() + k, v.end());
            return v[k];
          };
          REXGPU_INFO(
              "[carbon-gpu] frame time ms p50/p95/p99 {:.1f}/{:.1f}/{:.1f} | gpu time ms "
              "p50/p95/p99 {:.1f}/{:.1f}/{:.1f}",
              pct(frame_ms_hist_, 0.50), pct(frame_ms_hist_, 0.95), pct(frame_ms_hist_, 0.99),
              pct(gpu_ms_hist_, 0.50), pct(gpu_ms_hist_, 0.95), pct(gpu_ms_hist_, 0.99));
        }
        REXGPU_INFO(
            "[carbon-gpu] gpu time per frame: total {:.1f} ms | scene passes {:.1f}, other passes {:.1f}, "
            "resolves {:.1f}, present+tail {:.1f} (passes {:.0f}) | idle before the next frame {:.1f} "
            "(worst {:.1f}, {} frames)",
            stats_.gpu_total_s * 1000.0 / g, stats_.gpu_tag_s[kTagScenePass] * 1000.0 / g,
            stats_.gpu_tag_s[kTagOtherPass] * 1000.0 / g, stats_.gpu_tag_s[kTagResolve] * 1000.0 / g,
            stats_.gpu_tag_s[kTagEnd] * 1000.0 / g, stats_.gpu_passes / g,
            stats_.gpu_gaps ? stats_.gpu_gap_s * 1000.0 / stats_.gpu_gaps : 0.0,
            stats_.gpu_gap_max_s * 1000.0, stats_.gpu_gaps);
      }
    }
    if (REXCVAR_GET(carbon_gpu_stats)) {
      double f = double(std::max<uint64_t>(stats_frames_, 1));
      REXGPU_INFO(
          "[carbon-gpu] resolves per frame: copied {:.1f}, skipped as redundant {:.1f} | pixels "
          "copied {:.0f} k, skipped {:.0f} k | bandwidth copied {:.1f} MiB, avoided {:.1f} MiB "
          "(skip {}) | overwritten before sampled: {:.1f} resolves, {:.0f} k px, {:.1f} MiB | "
          "cubes from faces {:.2f}",
          stats_.resolves_copied / f, stats_.resolves_skipped / f,
          double(stats_.resolve_px_copied) / f / 1e3, double(stats_.resolve_px_skipped) / f / 1e3,
          double(stats_.resolve_bytes_copied) / f / (1024.0 * 1024.0),
          double(stats_.resolve_bytes_skipped) / f / (1024.0 * 1024.0),
          REXCVAR_GET(carbon_gpu_skip_redundant_resolves) ? "on" : "off",
          stats_.resolves_dead / f, double(stats_.resolve_px_dead) / f / 1e3,
          double(stats_.resolve_bytes_dead) / f / (1024.0 * 1024.0), stats_.cubes_from_faces / f);
    }
    if (REXCVAR_GET(carbon_gpu_stats) && !dest_agg_.empty()) {
      std::vector<const DestAgg*> top;
      for (auto& kv : dest_agg_) top.push_back(&kv.second);
      std::sort(top.begin(), top.end(), [](const DestAgg* a, const DestAgg* b) {
        return a->px * a->dead / std::max<uint32_t>(a->resolves, 1) >
               b->px * b->dead / std::max<uint32_t>(b->resolves, 1);
      });
      double f = double(std::max<uint64_t>(stats_frames_, 1));
      for (size_t i = 0; i < top.size() && i < 8; ++i) {
        const DestAgg& d = *top[i];
        REXGPU_INFO(
            "[carbon-gpu]   resolve dest {:08X} {}x{} fmt {} src pitch {} fmt {}: {:.2f}/frame, "
            "{:.2f}/frame overwritten before sampled",
            d.base, d.w, d.h, d.fmt, d.src_pitch, d.src_fmt, d.resolves / f, d.dead / f);
      }
    }
    if (stats_.ucp_draws) {
      REXGPU_INFO("[carbon-gpu] user clip planes: {:.1f} draws/frame (planes {:02X}){}",
                  stats_.ucp_draws / double(std::max<uint64_t>(stats_frames_, 1)), stats_.ucp_masks,
                  REXCVAR_GET(carbon_gpu_user_clip_planes) ? "" : " (off)");
    }
    if (stats_.blur_draws) {
      REXGPU_INFO("[carbon-gpu] speed blur: {:.2f}/frame, amount {:.3f}..{:.3f}{}",
                  stats_.blur_draws / double(std::max<uint64_t>(stats_frames_, 1)), stats_.blur_min,
                  stats_.blur_max, REXCVAR_GET(carbon_gpu_motion_blur) ? "" : " (off)");
    }
    if (stats_.headlight_holds) {
      REXGPU_INFO("[carbon-gpu] headlight guard: {} frame(s) drawn with the second headlight kept in place "
                  "({} draws edited)",
                  stats_.headlight_holds, stats_.headlight_edits);
    }
    if (!post_census_.empty()) {
      std::vector<std::pair<uint64_t, const PostCensus*>> top;
      for (auto& kv : post_census_) top.push_back({kv.first, &kv.second});
      std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) {
        return uint64_t(a.second->draws) * a.second->width * a.second->height >
               uint64_t(b.second->draws) * b.second->width * b.second->height;
      });
      double f = double(std::max<uint64_t>(stats_frames_, 1));
      for (size_t i = 0; i < top.size() && i < 16; ++i) {
        const PostCensus& c = *top[i].second;
        REXGPU_INFO("[carbon-gpu]   post draw ps {:016X} vs {:016X}: {:.2f}/frame, target {}x{}, "
                    "{} texture reads",
                    top[i].first, c.vs_hash, c.draws / f, c.width, c.height, c.reads);
      }
      post_census_.clear();
    }
    dest_agg_.clear();
    frame_ms_hist_.clear();
    gpu_ms_hist_.clear();
    stats_ = Stats();
    spike_reports_ = 0;
    stats_frames_ = 0;
    stats_start_ = now;
  }
}

}  // namespace carbon::gpu
