// Carbon native renderer: Vulkan backend.
//
// One command processor thread records everything. Each guest frame (ended
// by the guest's swap) is a "frame slot" with its own command buffers, fence
// and upload chunks; up to kFramesInFlight slots are on the GPU at once.
#pragma once

#include <array>
#include <cstdio>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <thread>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <rex/ui/vulkan/api.h>
#include <rex/ui/vulkan/mem_alloc.h>

#include "cmd_recorder.h"
#include "command_processor.h"
#include "gpu_common.h"
#include "shader_translator.h"
#include "texture_decode.h"

namespace rex::memory {
class Memory;
}
namespace rex::ui {
class Presenter;
}
namespace rex::ui::vulkan {
class VulkanProvider;
class VulkanDevice;
}

namespace carbon::gpu {

class GpuSystem;
class ShaderCompiler;

constexpr uint32_t kFramesInFlight = 3;
// Texture fetch swizzle selecting X, Y, Z, W in order.
constexpr uint32_t kSwizzleRgba = 0 | (1 << 3) | (2 << 6) | (3 << 9);

class Shader {
 public:
  xenos::ShaderType type;
  uint64_t hash = 0;
  std::vector<uint32_t> ucode;  // host byte order
  TranslatedShader translated;
  bool translated_ok = false;

  struct VsModule {
    VertexShaderVariant variant;
    VkShaderModule module = VK_NULL_HANDLE;
  };
  struct PsModule {
    PixelShaderVariant variant;
    VkShaderModule module = VK_NULL_HANDLE;
  };
  std::vector<VsModule> vs_modules;
  std::vector<PsModule> ps_modules;
};

struct RenderTarget {
  // Identity.
  uint32_t edram_base = 0;  // tiles
  uint32_t pitch = 0;       // pixels
  uint32_t guest_format = 0;
  bool is_depth = false;
  bool transfer_dst = true;  // can be a copy destination (not for depth with carbon_gpu_depth_zcull)
  // Unique stamp (from Renderer::rt_write_counter_) of the last change to the
  // contents: a recorded draw, a clear, or creation. Stamps are never reused, so
  // a recreated target at the same address cannot match an older resolve.
  uint64_t write_gen = 0;
  // Host image.
  VkImage image = VK_NULL_HANDLE;
  VmaAllocation allocation = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;           // attachment view
  VkImageView sample_view = VK_NULL_HANDLE;    // color: raw (UNORM) view; depth: depth aspect
  VkFormat format = VK_FORMAT_UNDEFINED;
  uint32_t width = 0, height = 0;    // host image
  uint32_t lw = 0, lh = 0;           // guest (logical) size
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  uint64_t last_used_frame = 0;
  uint64_t memory_bytes = 0;
  // Rows the game actually resolves from this target. Passes only cover these,
  // so oversized targets do not cost a full load and store per pass.
  uint32_t used_rows = 0;
};

// What a resolve copied into a region of a resolved texture. A later resolve with
// an identical signature copies exactly the same texels, so it can be skipped.
struct ResolveSig {
  const RenderTarget* src = nullptr;
  uint64_t src_gen = 0;
  int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // destination rectangle, host pixels
  int32_t dy = 0;
  int32_t exp_bias = 0;
  uint32_t swap_rb = 0;
  uint32_t depth = 0;
  bool sampled = false;  // Read by a draw or the present since this resolve (diagnostic).
  bool operator==(const ResolveSig& o) const {
    return src == o.src && src_gen == o.src_gen && x0 == o.x0 && y0 == o.y0 && x1 == o.x1 &&
           y1 == o.y1 && dy == o.dy && exp_bias == o.exp_bias && swap_rb == o.swap_rb &&
           depth == o.depth;
  }
  bool Overlaps(const ResolveSig& o) const {
    return x0 < o.x1 && o.x0 < x1 && y0 < o.y1 && o.y0 < y1;
  }
};

// A host image that holds guest texture data (decoded from memory, or the
// result of resolves).
struct Texture {
  GuestTexture guest;
  TextureFormatInfo format;
  VkImage image = VK_NULL_HANDLE;
  VmaAllocation allocation = VK_NULL_HANDLE;
  VkImageViewType view_type = VK_IMAGE_VIEW_TYPE_2D;
  uint32_t width = 1, height = 1, depth = 1, layers = 1, levels = 1;
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  // Views keyed by (swizzle, signed, view type).
  std::unordered_map<uint64_t, VkImageView> views;
  // Guest memory tracking.
  GuestTextureExtent extent;
  uint64_t content_hash = 0;
  uint64_t probe_hash = 0;          // ProbeExtent: a few pieces, checked between full hashes
  uint64_t last_hash_frame = 0;
  uint32_t hash_interval = 1;
  bool resolved = false;            // Contents come from GPU resolves.
  // Regions of a resolved texture whose current contents are known (most recent
  // last). Any resolve into an overlapping region replaces the entry.
  std::vector<ResolveSig> resolve_sigs;
  bool has_unsampled = false;
  float res_scale = 1.0f;           // host pixels per guest pixel (render scale)
  bool resolved_swap_rb = false;    // Last resolve swapped red/blue (copy_dest_swap).
  uint64_t resolved_memory_hash = 0;  // Guest memory hash when last resolved.
  uint64_t resolve_gen = 0;         // Bumped by every resolve that copies into it.
  uint64_t last_used_frame = 0;
  uint64_t memory_bytes = 0;
};

class Renderer {
 public:
  Renderer();
  ~Renderer();

  bool Initialize(GpuSystem* system, rex::ui::vulkan::VulkanProvider* provider,
                  rex::ui::Presenter* presenter, rex::memory::Memory* memory);
  void Shutdown();
  void InitializeShaderStorage(const std::filesystem::path& cache_root, uint32_t title_id);

  // Command processor thread.
  void OnCommandThreadStart();
  void OnCommandThreadStop();
  Shader* LoadShader(xenos::ShaderType type, const uint32_t* guest_be, uint32_t dword_count);
  void OnFloatConstantWritten(uint32_t index) {
    // index in dwords from c0.x; 1024 dwords per stage.
    float_constants_dirty_[index >> 10] = true;
  }
  void Draw(const RegisterFile& regs, Shader* vs, Shader* ps, const DrawInfo& info);
  void Resolve(const RegisterFile& regs);
  void Swap(const RegisterFile& regs, uint32_t frontbuffer_ptr, uint32_t width, uint32_t height,
            const GammaRamp& gamma);
  void FlushForWait() {}
  // Command processor time spent idle (ring empty) or in WAIT_REG_MEM, for the
  // per-frame spike report.
  void NoteCpIdle(double seconds) { frame_idle_s_ += seconds; }
  void NoteCpWait(double seconds) { frame_wait_s_ += seconds; }
  void OnPrimaryBufferEnd() {}

  // Helpers shared by the parts of the renderer.
  const rex::ui::vulkan::VulkanDevice* device() const { return vulkan_device_; }

 private:
  // ---- Frames and submission ----
  struct UploadChunk {
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    uint8_t* mapped = nullptr;
    VkDeviceSize size = 0;
    VkDescriptorSet set0 = VK_NULL_HANDLE;  // UBOs + vertex data over this chunk
  };
  struct Frame {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer upload_cb = VK_NULL_HANDLE;  // texture uploads, before draws
    VkCommandBuffer cb = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    bool submitted = false;
    uint64_t number = 0;
    std::vector<uint32_t> chunks;  // indices into upload_chunks_
    VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
    std::vector<std::function<void()>> deferred_destroy;
  };
  struct UploadAllocation {
    uint8_t* ptr = nullptr;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    uint32_t chunk = 0;
  };

  bool BeginFrame();
  void EndFrame(bool present, const std::function<void(VkCommandBuffer)>& present_fn);
  Frame& frame() { return frames_[frame_index_]; }
  bool AcquireChunk();
  // Ensures `bytes` fit in the current chunk (so one draw stays in one chunk).
  void ReserveUpload(VkDeviceSize bytes);
  UploadAllocation Upload(VkDeviceSize size, VkDeviceSize alignment);
  VkDescriptorSet AllocateDescriptorSet(VkDescriptorSetLayout layout);
  void DeferDestroy(std::function<void()> fn) { frame().deferred_destroy.push_back(std::move(fn)); }

  // ---- Rendering instance (dynamic rendering) ----
  struct PassState {
    RenderTarget* color[4] = {};
    RenderTarget* depth = nullptr;
    uint32_t width = 0, height = 0;
  };
  void EndRendering();
  bool BeginRendering(const PassState& pass);
  bool rendering_ = false;
  PassState current_pass_;

  // ---- Barriers ----
  void TransitionImage(VkCommandBuffer cb, VkImage image, VkImageAspectFlags aspect,
                       VkImageLayout& layout, VkImageLayout new_layout, uint32_t levels = VK_REMAINING_MIP_LEVELS,
                       uint32_t layers = VK_REMAINING_ARRAY_LAYERS);

  // ---- Render targets (render_targets.cpp) ----
  RenderTarget* GetRenderTarget(bool depth, uint32_t edram_base, uint32_t pitch, uint32_t format,
                                uint32_t min_height);
  VkFormat ColorTargetFormat(xenos::ColorRenderTargetFormat f) const;
  VkFormat DepthTargetFormat(xenos::DepthRenderTargetFormat f) const;
  bool CreateRenderTargetImage(RenderTarget& rt, uint32_t width, uint32_t height);
  std::unordered_map<uint64_t, std::unique_ptr<RenderTarget>> render_targets_;

  // ---- Resolves (render_targets.cpp) ----
  bool CreateResolvePipelines();
  VkPipeline GetResolvePipeline(VkFormat dest_format, bool depth_source);
  std::unordered_map<uint64_t, VkPipeline> resolve_pipelines_;
  VkDescriptorSetLayout resolve_set_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout resolve_pipeline_layout_ = VK_NULL_HANDLE;
  VkShaderModule resolve_vs_ = VK_NULL_HANDLE;
  VkShaderModule resolve_ps_color_ = VK_NULL_HANDLE;
  VkShaderModule resolve_ps_depth_ = VK_NULL_HANDLE;
  VkSampler point_sampler_ = VK_NULL_HANDLE;

  // ---- Textures (textures.cpp) ----
  Texture* GetTexture(const GuestTexture& guest, bool allow_upload);
  // GetTexture's per-use work for a memory texture already found: the periodic re-check of its
  // guest memory (re-uploaded if it changed) and last_used_frame.
  void RecheckTexture(Texture& t);
  Texture* FindResolvedTexture(uint32_t base_address, uint32_t width, uint32_t height);
  // `y_offset` receives the first row of the resolve in the returned texture
  // (non-zero for tiles resolved into a texture that starts above them).
  Texture* GetOrCreateResolveTexture(uint32_t base_address, uint32_t width, uint32_t height,
                                     xenos::TextureFormat format, uint32_t& y_offset);
  bool CreateTextureImage(Texture& t, VkImageUsageFlags extra_usage);
  // A resolved texture holding `address` as its row `rows` (the texture itself, or a taller
  // one the address falls in), with room for `height` rows from there.
  Texture* FindResolvedRegion(uint32_t address, uint32_t width, uint32_t height, uint32_t& rows);
  // Cube maps the game draws face by face (the car reflections): each face is resolved to its
  // place in the cube, but resolves never reach guest memory, so a cube fetch decoded from memory
  // sees none of it. The cube is put together on the GPU from the six resolved faces instead.
  Texture* GetCubeFromResolvedFaces(const GuestTexture& guest);
  struct CubeFromFaces {
    std::unique_ptr<Texture> cube;
    Texture* faces[6] = {};
    uint64_t gens[6] = {};
  };
  std::unordered_map<uint64_t, CubeFromFaces> cubes_from_faces_;
  // The six FindResolvedRegion lookups of a cube, kept until the next resolve (resolve_epoch_):
  // the reflection cube is sampled by most car draws, and memory cubes always found nothing.
  struct CubeLookup {
    uint64_t epoch = ~0ull;
    Texture* faces[6] = {};
    uint32_t rows[6] = {};
    uint32_t found = 0;
  };
  std::unordered_map<uint64_t, CubeLookup> cube_lookups_;
  uint64_t resolve_epoch_ = 0;  // bumped by every resolve and resolved texture made or freed
  std::unordered_set<uint64_t> cube_logged_;
  void UploadTexture(Texture& t);
  VkImageView GetTextureView(Texture& t, uint32_t swizzle, bool use_signed,
                             VkImageViewType view_type);
  VkSampler GetSampler(const xenos::xe_gpu_texture_fetch_t& fetch, const TextureBinding& binding,
                       bool render_source);
  void BindTextures(const RegisterFile& regs, Shader* shader, uint32_t set_index,
                    DrawConstants& constants, VkDescriptorSet& set_out);
  void CreateNullTextures();
  std::unordered_multimap<uint32_t, std::unique_ptr<Texture>> textures_;  // by base address
  std::vector<Texture*> resolved_textures_;
  std::unordered_map<uint64_t, VkSampler> samplers_;
  struct NullTexture {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
  };
  NullTexture null_2d_, null_3d_, null_2d_array_, null_cube_;
  bool bc_supported_ = false;

  // ---- Shaders and pipelines ----
  VkShaderModule GetVertexShaderModule(Shader* vs, const VertexShaderVariant& variant);
  VkShaderModule GetPixelShaderModule(Shader* ps, const PixelShaderVariant& variant);
  VkShaderModule CreateModuleFromGlsl(const std::string& glsl, bool vertex, const char* what);
  VkDescriptorSetLayout GetTextureSetLayout(uint32_t count);
  VkPipelineLayout GetPipelineLayout(uint32_t vs_textures, uint32_t ps_textures);
  struct PipelineKey;
  VkPipeline GetPipeline(const PipelineKey& key);
  VkPipeline BuildPipeline(const PipelineKey& key, VkPipelineLayout layout);
  void PipelineWorker();
  void SavePipelineCacheIfDue(double min_interval);

  // Pipeline warm-up: the pipelines used in earlier sessions are recorded (with
  // shader modules named by their SPIR-V cache key) and rebuilt on the workers
  // at start, so the first time a scene appears costs nothing.
  VkShaderModule ModuleForKey(uint64_t key);
  void RecordWarmPipeline(const PipelineKey& key);
  void RunPipelineWarmup();
  void SaveWarmList();
  std::mutex module_mutex_;
  std::unordered_map<uint64_t, VkShaderModule> modules_by_key_;
  std::unordered_map<VkShaderModule, uint64_t> module_keys_;
  std::mutex warm_mutex_;
  std::vector<uint8_t> warm_records_;
  std::unordered_set<uint64_t> warm_seen_;
  bool warm_dirty_ = false;
  std::atomic<bool> warmup_pending_{false};
  std::filesystem::path warm_path_;
  struct PipelineJob {
    std::shared_ptr<PipelineKey> key;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    uint64_t hash = 0;
    bool warm = false;  // queued by RunPipelineWarmup (counted for its "finished" line)
  };
  std::atomic<uint32_t> warm_remaining_{0};
  std::atomic<uint32_t> warm_queued_{0};
  std::atomic<double> warm_started_{0.0};
  std::mutex pipeline_mutex_;
  std::condition_variable pipeline_cv_;
  std::deque<PipelineJob> pipeline_jobs_;
  std::vector<std::thread> pipeline_workers_;
  bool pipeline_stop_ = false;
  // The driver's pipeline cache is written shortly after new pipelines appear
  // (sessions usually end by the app being killed, never by a clean shutdown).
  std::mutex pipeline_cache_save_mutex_;
  std::atomic<bool> pipeline_cache_dirty_{false};
  double pipeline_cache_saved_at_ = 0.0;
  void SavePipelineCache();

  // ---- Draw helpers ----
  struct VertexRange {
    bool known = false;
    uint32_t min_index = 0, max_index = 0;  // vertex indices, after the index offset
  };
  bool SetupVertexData(const RegisterFile& regs, Shader* vs, DrawConstants& constants,
                       const VertexRange& range);
  // Persistent copy of guest vertex buffers, refreshed by page hash.
  bool CreateVertexArena();
  bool ArenaFetch(uint64_t key, uint32_t address, uint32_t size, uint32_t lo, uint32_t hi,
                  uint32_t& dword_offset);
  // Entries and their page records live in flat vectors and an open-addressing index, so that
  // starting the arena over is a few clears with no frees. With a std::unordered_map of entries,
  // each holding three std::vectors, starting over freed ~120,000 nodes and ~360,000 vectors at
  // once, and that frame took 1.2-3.3 s on the console (the freezes every few minutes in races).
  struct ArenaPage {
    uint64_t hash = 0;  // 0 = page not copied yet
    uint64_t checked = 0;
    uint64_t sparse = 0;        // hash of one 64-byte line in eight (carbon_gpu_vertex_sparse_check)
    uint64_t full_checked = 0;  // last frame the whole page was hashed
    uint8_t interval = 1;
  };
  struct ArenaEntry {
    uint64_t key = 0;
    uint32_t offset = 0;  // bytes in the arena
    uint32_t size = 0;
    uint32_t first_page = 0;  // in arena_pages_
    uint32_t pages = 0;
    bool dynamic = false;  // the game rewrote this buffer before: check its pages on every draw
  };
  std::vector<ArenaEntry> arena_entry_list_;
  std::vector<ArenaPage> arena_pages_;
  std::vector<uint64_t> arena_slot_key_;
  std::vector<uint32_t> arena_slot_entry_;  // index in arena_entry_list_
  std::vector<uint8_t> arena_slot_state_;   // 0 empty, 1 erased, 2 live
  size_t arena_slots_used_ = 0;             // live + erased
  size_t arena_live_ = 0;
  // Full 64-bit mix (murmur3 finalizer). The key is address << 32 | size, and a plain multiply kept
  // only the size in the low bits: every buffer of the same size fell into one probe cluster, so the
  // vertex phase grew from 1.2 to 5 us per draw as the arena filled, and growing the table took 355 ms
  // (console, session 15). Measured with synthetic keys: 625 probes per insert before, 0.4 after.
  static size_t ArenaSlotHash(uint64_t key) {
    key ^= key >> 33;
    key *= 0xFF51AFD7ED558CCDull;
    key ^= key >> 33;
    key *= 0xC4CEB9FE1A85EC53ull;
    key ^= key >> 33;
    return size_t(key);
  }
  uint32_t ArenaLookup(uint64_t key) const;  // UINT32_MAX if absent
  void ArenaInsert(uint64_t key, uint32_t entry);
  void ArenaErase(uint64_t key);
  void ArenaClear();
  VkBuffer arena_buffer_ = VK_NULL_HANDLE;
  VmaAllocation arena_allocation_ = VK_NULL_HANDLE;
  uint8_t* arena_mapped_ = nullptr;
  VkDeviceSize arena_size_ = 0;
  VkDeviceSize arena_used_ = 0;
  bool arena_reset_pending_ = false;
  std::unordered_map<uint64_t, uint8_t> arena_changes_;  // >= 3: treated as dynamic

  // nfsmw-nx's NVK draw-path improvements (carbon_gpu_nvk_improvements), refreshed once per submission.
  void UpdateNvkImprovements();
  bool nvk_prefetch_ = false;
  bool nvk_improvements_logged_ = false;
  uint32_t nvk_off_reported_ = 0;

  // Frees textures and render targets that have not been used for a while.
  void EvictResources();
  uint64_t texture_bytes_ = 0;
  uint64_t texture_budget_bytes_ = 0;
  uint64_t render_target_bytes_ = 0;
  void ComputeViewport(const RegisterFile& regs, uint32_t rt_width, uint32_t rt_height,
                       DrawConstants& constants, VkViewport& viewport, VkRect2D& scissor);

  // ---- Presentation ----
  bool CreatePresentPipeline();
  void RecordPresent(VkCommandBuffer cb, VkImageView source, uint32_t source_width,
                     uint32_t source_height, float source_scale, VkImage dest, VkImageView dest_view, uint32_t width,
                     uint32_t height, bool dest_written_before, bool swap_rb);
  VkPipeline present_pipeline_ = VK_NULL_HANDLE;
  VkPipelineLayout present_pipeline_layout_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout present_set_layout_ = VK_NULL_HANDLE;
  VkBuffer gamma_buffer_ = VK_NULL_HANDLE;
  VmaAllocation gamma_allocation_ = VK_NULL_HANDLE;
  uint32_t* gamma_mapped_ = nullptr;
  VkSampler linear_sampler_ = VK_NULL_HANDLE;

  // ---- GPU timing (timestamp queries, read back a few frames later) ----
  enum GpuTag : uint8_t { kTagStart, kTagScenePass, kTagOtherPass, kTagResolve, kTagEnd, kTagCount };
  static constexpr uint32_t kMaxStamps = 192;
  struct StampInfo {
    uint32_t width = 0, height = 0, format = 0, draws = 0;
    uint64_t ps_hash = 0, vs_hash = 0;
    uint8_t colors = 0;
    bool depth = false;
    // Union of the draws' scissors (pixels of the pass) and the targets, to see what each pass of a
    // type covers (predicated tiling: one scene in screen strips).
    int32_t box[4] = {0, 0, 0, 0};
    uint32_t color_id = 0, depth_id = 0;
    float ms = 0.0f;
  };
  struct PassAgg {
    StampInfo info;
    double seconds = 0;
    uint32_t count = 0;
    uint64_t draws = 0;
    std::vector<StampInfo> last_frame;  // the passes of this type in the last frame read
    uint64_t last_frame_no = 0;
  };
  void GpuStamp(GpuTag tag, const StampInfo* info = nullptr);
  StampInfo ts_info_[kFramesInFlight][kMaxStamps];
  std::unordered_map<uint64_t, PassAgg> pass_agg_;
  std::string skip_ps_text_;              // carbon_gpu_skip_ps, as last parsed
  std::unordered_set<uint64_t> skip_ps_;

  // carbon_gpu_light_watch (debug): one record per distinct constant set per frame.
  struct LightWatchRecord {
    uint64_t frame;
    double time;
    uint64_t ps;
    uint32_t draws;
    uint32_t indices;
    float c[16][4];
  };
  static_assert(sizeof(LightWatchRecord) == 288);
  static constexpr uint32_t kLightWatchMaxRecords = 400000;  // ~110 MiB
  struct LightWatchVsRecord {
    uint64_t frame;
    uint64_t vs;
    uint64_t ps;
    uint32_t draw_index;        // draws before it in this frame
    uint32_t prev_frame_draws;  // draws in the previous frame
    uint32_t count;             // slots filled in c
    uint32_t pad;
    float c[64][4];
  };
  static_assert(sizeof(LightWatchVsRecord) == 1064);
  void LightWatch(const RegisterFile& regs, const Shader* vs, const Shader* ps, const DrawInfo& info);
  FILE* light_watch_vs_file_ = nullptr;
  uint32_t light_watch_vs_records_ = 0;
  uint32_t light_frame_draws_ = 0;
  uint32_t light_prev_frame_draws_ = 0;
  uint64_t light_count_frame_ = ~uint64_t(0);
  void FlushLightWatch();
  std::string light_watch_text_;
  std::vector<uint64_t> light_watch_ps_;
  std::vector<LightWatchRecord> light_sets_;
  uint64_t light_sets_frame_ = ~uint64_t(0);
  FILE* light_watch_file_ = nullptr;
  bool light_watch_failed_ = false;
  uint32_t light_watch_records_ = 0;
  uint32_t light_watch_flushes_ = 0;
  static constexpr uint64_t kSpeedBlurBlendPs = 0xD92CA043533999AFull;  // carbon_gpu_motion_blur
  // The world's headlight pass (carbon_gpu_headlight_guard): c0/c2/c4 are the player's headlight
  // (direction, position, up), c1/c3/c5 the second headlight, another car's.
  static constexpr uint64_t kHeadlightPs = 0x2B523F819FA65EDEull;
  // Where a shader holds the second headlight (upload slots, -1 = not found). Learned by
  // looking for the exact values of the headlight pass's c1/c3/c5 in the shader's constants.
  struct HeadlightSlots {
    int16_t dir = -1, pos = -1, up = -1;
    uint8_t checks = 0;          // frames the shader was compared in
    bool logged = false;
    uint64_t last_frame = ~uint64_t(0);
  };
  void HeadlightFrame(const RegisterFile& regs, const Shader* vs, const Shader* ps);
  void HeadlightDecide(const float cur[3][4]);
  void HeadlightLearn(HeadlightSlots& e, const Shader* s, uint32_t stage, const float* values,
                      uint32_t count);
  static void ReadUploadSlots(const RegisterFile& regs, const Shader* s, uint32_t stage,
                              float (*out)[4], uint32_t max_slots, uint32_t* count);
  struct {
    uint64_t frame = ~uint64_t(0);  // frame of the last decision
    bool decided = false;           // the frame's second headlight has been seen
    bool hold = false;              // this frame draws with `kept` instead of the game's values
    bool have = false;
    uint64_t kept_frame = 0;        // frame `kept` was last confirmed in
    float kept[3][4] = {};          // accepted direction, position, up
    float cur[3][4] = {};           // the game's values this frame
    uint32_t pending = 0;           // frames in a row the headlight has been held at a new place
    float pending_pos[3] = {};
    // Before the frame's decision: constants of shaders not yet classified, matched afterwards.
    struct Candidate {
      uint64_t key;
      uint64_t hash;
      uint8_t stage;
      uint16_t slot;
      uint32_t xyz[3];
    };
    std::vector<Candidate> candidates;
  } headlight_guard_;
  std::unordered_map<uint64_t, HeadlightSlots> headlight_slots_;  // key: shader hash ^ stage
  // carbon_gpu_flash_probe (debug): first-draw constants of every shader in the last frames, to
  // see what else changes in the frames the headlight guard holds.
  struct FlashSnap {
    uint32_t count = 0;   // slots in c
    uint32_t draws = 0;
    float c[64][4];
  };
  struct FlashFrame {
    uint64_t frame = ~uint64_t(0);
    bool hold = false;
    uint32_t draws = 0;
    std::unordered_map<uint64_t, FlashSnap> shaders;  // key: shader hash ^ stage
  };
  void FlashProbe(const RegisterFile& regs, const Shader* vs, const Shader* ps);
  void FlashProbeReport(const FlashFrame& before2, const FlashFrame& before, const FlashFrame& held);
  FlashFrame flash_frames_[3];  // [0] two frames ago, [1] the previous frame, [2] this frame
  uint32_t flash_reports_ = 0;
  struct PostCensus {  // carbon_gpu_post_census
    uint64_t vs_hash = 0;
    uint32_t draws = 0, width = 0, height = 0, reads = 0;
  };
  std::unordered_map<uint64_t, PostCensus> post_census_;
  uint32_t pass_draws_ = 0;
  int32_t pass_box_[4] = {0, 0, 0, 0};
  bool pass_box_valid_ = false;
  uint32_t debug_mode_ = 0;
  float max_anisotropy_ = 16.0f;
  // Render resolution scale: host pixels per guest pixel for render targets and
  // resolved images. Everything the game sees stays in guest pixels.
  float res_scale_ = 1.0f;
  uint32_t Scaled(uint32_t v) const {
    return res_scale_ == 1.0f ? v : std::max(1u, uint32_t(std::ceil(float(v) * res_scale_)));
  }

  // State already set on the current command buffer, so repeated draws skip the
  // redundant Vulkan calls. Reset whenever something else may have changed it.
  struct CmdCache {
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkViewport viewport = {};
    VkRect2D scissor = {};
    bool viewport_valid = false, scissor_valid = false;
    float depth_bias[2] = {};
    bool depth_bias_valid = false;
    float blend[4] = {};
    bool blend_valid = false;
    uint32_t stencil[6] = {};
    bool stencil_valid = false;
    VkDescriptorSet set1 = VK_NULL_HANDLE, set2 = VK_NULL_HANDLE;
    uint32_t vs_textures = UINT32_MAX, ps_textures = UINT32_MAX;
    VkBuffer index_buffer = VK_NULL_HANDLE;
    VkDeviceSize index_offset = 0;
    VkIndexType index_type = VK_INDEX_TYPE_UINT16;
  } cmd_;
  // Texture descriptor sets already built this frame, by binding contents.
  // Flat, allocation-free per-frame tables (the unordered_maps cost a malloc per insert and a free
  // per entry each frame: 3 % of the renderer thread's samples in Race Wars starts). A slot whose
  // stamp is not the current one is empty, so starting over is one increment.
  static constexpr uint32_t kSetCacheSize = 8192;  // power of two
  static constexpr uint32_t kCacheProbes = 16;
  struct SetCacheSlot {
    uint64_t key = 0;
    uint64_t stamp = 0;
    VkDescriptorSet set = VK_NULL_HANDLE;
  };
  std::vector<SetCacheSlot> set_cache_;
  uint64_t set_cache_stamp_ = 1;
  // Whole BindTextures results this frame, by shader and the raw fetch constants it reads: a
  // draw that repeats them (the second scene tile, the reflection faces, objects sharing a
  // material) skips the texture, sampler and view lookups. Valid while the textures it used have
  // not been resolved into again (resolve_gen) and no resolved texture appeared (epoch).
  static constexpr uint32_t kBindCacheMax = 8;
  static constexpr uint32_t kBindInfoMax = 16;
  struct TextureBindEntry {
    uint64_t key = 0;
    const Shader* shader = nullptr;
    uint64_t epoch = 0;
    VkDescriptorSet set = VK_NULL_HANDLE;
    uint32_t count = 0;
    uint32_t raw[kBindCacheMax * 6];
    struct Slot {
      uint32_t fi;
      uint32_t info[3];
      float size[4];
      float uv[2];
      Texture* texture;
      uint64_t gen;
      uint32_t resolved_base;  // a resolved texture found by address: still the one found
      bool cube_from_faces;    // put together from resolved faces: refreshed and checked on reuse
    } slots[kBindCacheMax];
    // For a later frame (the descriptor set itself is per frame): the image infos, valid while
    // no texture was created as resolved or evicted (texture_bind_gen_) and the anisotropy cap is
    // the same. info_count 0 = not kept (cubes, or more than kBindInfoMax descriptors).
    uint64_t gen = 0;
    float aniso = 0.0f;
    uint32_t info_count = 0;
    VkDescriptorImageInfo infos[kBindInfoMax];
  };
  static constexpr uint32_t kBindCacheSize = 8192;  // power of two; Race Wars starts build 3,000+ a frame
  std::vector<TextureBindEntry> texture_bind_cache_;  // empty unless epoch == texture_bind_epoch_
  uint64_t texture_bind_epoch_ = 1;
  uint64_t texture_bind_gen_ = 1;
  // carbon_gpu_texture_bind_diag: keys of this and the previous frame with one fetch dword zeroed.
  std::unordered_set<uint64_t> bind_diag_prev_[6], bind_diag_cur_[6];
  uint64_t bind_diag_frame_ = 0;  // bumped when a resolved texture is created or textures are evicted
  std::vector<uint32_t> scratch_indices_;
  // Fused index conversion for plain indexed draws: converts into the upload
  // buffer and returns the range of vertex indices used.
  struct IndexRange {
    uint32_t lo = UINT32_MAX, hi = 0;
  };
  bool bloom_enabled_ = true;
  int32_t fps_cap_ = 0;

#if defined(__ANDROID__)
  // ADPF (Android Dynamic Performance Framework): hint session that tells the
  // OS scheduler how long frames take and what the target is, so it can scale
  // clocks down on light frames instead of running flat-out (reduces heat).
  // Loaded at runtime via dlopen so the binary runs on all Android versions;
  // on devices that don't have the API it's a no-op.
  bool adpf_init_tried_ = false;
  int32_t adpf_last_cap_ = -1;
  void* adpf_session_ = nullptr;
  int (*adpf_report_fn_)(void*, int64_t) = nullptr;
  int (*adpf_update_fn_)(void*, int64_t) = nullptr;
  void InitAdpf();
#endif
  // Secondary views on a budget (car reflection cube faces, rear-view mirror):
  // throttled passes skip their draws and the resolve that follows, so the
  // texture keeps the previous update.
  int32_t reflection_faces_ = 6;
  bool mirror_half_rate_ = false;
  uint32_t cube_face_in_frame_ = 0;
  RenderTarget* skip_resolve_rt_ = nullptr;
  double cap_next_ = 0.0;
  uint64_t pass_ps_hash_ = 0, pass_vs_hash_ = 0;
  // Per-frame breakdown, reported for frames that miss 25 ms.
  double frame_idle_s_ = 0, frame_wait_s_ = 0, frame_texture_s_ = 0, frame_draw_s_ = 0;
  uint32_t frame_textures_ = 0, frame_pipeline_builds_ = 0, spike_reports_ = 0;
  void ReadGpuStamps(uint32_t slot);
  VkQueryPool ts_pool_[kFramesInFlight] = {};
  // carbon_gpu_ps_timing: GPU time per pixel shader inside the big scene passes (1024+ wide, with
  // depth), one frame in 30: a timestamp wherever the pixel shader changes.
  static constexpr uint32_t kPsStamps = 2048;
  VkQueryPool ps_pool_[kFramesInFlight] = {};
  uint32_t ps_count_[kFramesInFlight] = {};
  bool ps_active_[kFramesInFlight] = {};
  uint64_t ps_stamp_hash_[kFramesInFlight][kPsStamps] = {};  // shader from stamp i to i + 1
  uint32_t ps_stamp_draws_[kFramesInFlight][kPsStamps] = {};
  // Pass of stamp i: width << 16 | height, and whether it is a big scene pass (depth, 1024+ wide).
  uint32_t ps_stamp_dims_[kFramesInFlight][kPsStamps] = {};
  bool ps_stamp_big_[kFramesInFlight][kPsStamps] = {};
  uint64_t ps_current_hash_ = 0;
  bool ps_open_ = false;
  struct PsTime {
    double seconds = 0;
    uint64_t draws = 0;
  };
  std::unordered_map<uint64_t, PsTime> ps_time_;
  // The other passes, by pixel shader and pass size.
  std::map<std::pair<uint64_t, uint32_t>, PsTime> ps_time_other_;
  uint32_t ps_frames_ = 0;
  void PsStamp(uint64_t hash);
  void ReadPsStamps(uint32_t slot);
  uint32_t ts_count_[kFramesInFlight] = {};
  uint8_t ts_tag_[kFramesInFlight][kMaxStamps] = {};
  bool ts_valid_[kFramesInFlight] = {};
  float ts_period_ns_ = 0.0f;
  PFN_vkCmdWriteTimestamp pfn_write_timestamp_ = nullptr;
  PFN_vkGetQueryPoolResults pfn_get_query_results_ = nullptr;
  uint64_t gpu_last_end_ts_ = 0;      // GPU clock at the end of the last frame read
  uint64_t gpu_last_end_frame_ = 0;   // its frame number

  // ---- State ----
  GpuSystem* system_ = nullptr;
  rex::ui::vulkan::VulkanProvider* provider_ = nullptr;
  const rex::ui::vulkan::VulkanDevice* vulkan_device_ = nullptr;
  rex::ui::Presenter* presenter_ = nullptr;
  rex::memory::Memory* memory_ = nullptr;
  uint8_t* physical_base_ = nullptr;
  VkDevice vk_device_ = VK_NULL_HANDLE;
  VmaAllocator allocator_ = VK_NULL_HANDLE;
  PFN_vkCmdCopyImage pfn_copy_image_ = nullptr;
  CmdRecorder rec_;  // every vkCmd* of the renderer goes through it

  std::array<Frame, kFramesInFlight> frames_;
  uint32_t frame_index_ = 0;
  uint64_t frame_number_ = 1;
  bool frame_open_ = false;

  std::vector<UploadChunk> upload_chunks_;
  std::vector<uint32_t> free_chunks_;
  uint32_t current_chunk_ = UINT32_MAX;
  VkDeviceSize chunk_offset_ = 0;
  VkDeviceSize chunk_size_ = 32u << 20;
  VkDeviceSize ubo_alignment_ = 256;
  VkDeviceSize storage_alignment_ = 256;

  VkDescriptorSetLayout set0_layout_ = VK_NULL_HANDLE;
  VkDescriptorPool set0_pool_ = VK_NULL_HANDLE;
  std::vector<VkDescriptorSetLayout> texture_set_layouts_;  // by count
  std::unordered_map<uint32_t, VkPipelineLayout> pipeline_layouts_;
  VkPipelineCache pipeline_cache_ = VK_NULL_HANDLE;
  std::filesystem::path pipeline_cache_path_;
  std::unordered_map<uint64_t, VkPipeline> pipelines_;
  std::unordered_map<uint64_t, std::unique_ptr<Shader>> shaders_;
  std::unique_ptr<ShaderCompiler> compiler_;
  VkShaderModule null_ps_module_ = VK_NULL_HANDLE;

  // Per-frame upload dedupe: guest (address, size) -> dword offset in chunk.
  // Vertex buffers that go through the upload chunk (not the arena), per chunk: flat table with linear
  // probing, emptied by bumping the stamp. Keyed by buffer and the byte range copied.
  struct VertexUploadSlot {
    uint64_t key = 0;
    uint64_t hash = 0;  // contents when copied: a rewrite later in the same chunk gets a new copy
    uint32_t lo = 0, hi = 0;
    uint32_t stamp = 0;
    uint32_t dword_offset = 0;
  };
  static constexpr size_t kVertexUploadSlots = 4096;
  static constexpr size_t kVertexUploadProbes = 8;
  std::vector<VertexUploadSlot> vertex_upload_slots_;
  uint32_t vertex_upload_stamp_ = 1;
  uint32_t vertex_upload_cache_chunk_ = UINT32_MAX;

  // Float constant upload reuse.
  bool float_constants_dirty_[2] = {true, true};
  VkDeviceSize last_constant_offset_[2] = {};
  uint32_t last_constant_chunk_[2] = {UINT32_MAX, UINT32_MAX};
  uint32_t last_constant_count_[2] = {};
  // Layout of the last upload: the packed shader's register map, or null for registers 0..n-1.
  const std::vector<uint16_t>* last_constant_map_[2] = {};

  // Statistics (logged periodically).
  enum SkipReason : uint32_t {
    kSkipNoShader,
    kSkipEdramMode,
    kSkipPsFailed,
    kSkipMemexport,
    kSkipPrimitive,
    kSkipNoPitch,
    kSkipNoTarget,  // Nothing written: color writes masked off, no depth/stencil.
    kSkipModules,
    kSkipCullAll,
    kSkipPipeline,
    kSkipScissor,
    kSkipVertices,
    kSkipNoIndices,
    kSkipReasonCount,
  };
  struct Stats {
    uint32_t draws = 0, draws_skipped = 0, resolves = 0, passes = 0, pipelines_created = 0;
    // Resolves that copied texels, and redundant ones skipped (same source contents,
    // same rectangle and parameters, destination region untouched since).
    uint32_t resolves_copied = 0, resolves_skipped = 0;
    uint64_t resolve_px_copied = 0, resolve_px_skipped = 0;
    uint64_t resolve_bytes_copied = 0, resolve_bytes_skipped = 0;  // source read + dest write
    // Copied resolves whose result was overwritten before anything sampled it.
    uint32_t resolves_dead = 0;
    uint64_t resolve_px_dead = 0, resolve_bytes_dead = 0;
    uint32_t textures_uploaded = 0, shaders_compiled = 0;
    uint64_t upload_bytes = 0, arena_bytes = 0, arena_draws = 0, chunk_vertex_draws = 0;
    uint32_t evicted = 0, throttled = 0;
    uint32_t cubes_from_faces = 0;  // cube maps put together from resolved faces
    uint32_t blur_draws = 0;        // speed blur blends (carbon_gpu_motion_blur)
    uint32_t headlight_holds = 0;   // frames whose second headlight was held (carbon_gpu_headlight_guard)
    uint32_t headlight_edits = 0;   // draws whose constants were edited for it
    uint32_t ucp_draws = 0;         // draws with user clip planes on
    uint32_t ucp_masks = 0;         // which planes
    float blur_min = 1e30f, blur_max = -1e30f;
    double draw_s = 0, resolve_s = 0, swap_s = 0, fence_s = 0, worst_ms = 0;
    // Draw CPU time by phase (carbon_gpu_draw_profile) and upload bytes by kind.
    double phase_s[7] = {};
    // Swap breakdown: command buffer end + queue submit, and the presenter call around it.
    double submit_s = 0, present_s = 0, cap_sleep_s = 0;
    uint64_t upload_kind_bytes[5] = {};
    // Float constant uploads: by packed shaders, by relatively addressed ones (whole 4 KiB), and
    // the bytes the packed ones saved against uploading registers 0..highest read.
    uint32_t tex_binds_reused = 0, tex_binds_carried = 0, tex_binds_built = 0;
    // Why a built bind was not carried: 0 no entry, 1 entry of another frame but generation,
    // 2 not kept (cube / many descriptors / anisotropy), 3 shader or fetch constants differ,
    // 4 resolved lookup changed, 5 layout not read-only, 6 same-frame entry not valid.
    uint32_t carry_miss[7] = {};
    // "No entry" binds whose key, with fetch constant dword d zeroed in every binding, was seen
    // in the previous frame: which dword changes between frames.
    uint32_t carry_diag[6] = {};
    uint32_t bind_gen_bumps = 0;
    // Bytes hashed to find changed guest data: vertex pages (static, sparse samples, dynamic),
    // vertex buffers uploaded per draw, textures.
    uint64_t hash_bytes[5] = {};
    uint32_t const_uploads_packed = 0, const_uploads_full = 0;
    uint64_t const_bytes_saved = 0;
    double gpu_total_s = 0, gpu_tag_s[5] = {};
    uint32_t gpu_frames = 0, gpu_passes = 0;
    // GPU idle time between the end of one frame's commands and the start of the next one's.
    double gpu_gap_s = 0, gpu_gap_max_s = 0;
    uint32_t gpu_gaps = 0;
    uint32_t slow25 = 0, slow34 = 0, slow50 = 0;
    uint32_t skip[kSkipReasonCount] = {};
  } stats_;
  // What the next Upload() calls are for (UploadKind), for the per-kind byte counters.
  uint32_t upload_kind_ = 4;
  void Skip(SkipReason reason) {
    ++stats_.draws_skipped;
    ++stats_.skip[reason];
    if (tracing_) {
      REXGPU_WARN("[carbon-gpu] trace: draw skipped, reason {}", uint32_t(reason));
    }
  }
  // Frame tracing (carbon_gpu_trace_frame): logs every pass, draw and resolve.
  bool tracing_ = false;
  bool ucp_logged_ = false;
  uint64_t stats_frames_ = 0;
  double stats_start_ = 0.0;
  // Frame pacing for the Android fps overlay (rex_gpu_report_fps), every 0.5 s.
  double overlay_start_ = 0.0, overlay_last_swap_ = 0.0, overlay_worst_ms_ = 0.0;
  uint32_t overlay_frames_ = 0;
  uint64_t rt_write_counter_ = 0;
  // Per destination (guest address, size, format, source pitch): resolves and how many were
  // overwritten before being sampled, for the stats window.
  struct DestAgg {
    uint32_t base = 0, w = 0, h = 0, fmt = 0, src_pitch = 0, src_fmt = 0;
    uint32_t resolves = 0, dead = 0;
    uint64_t px = 0;
  };
  std::unordered_map<uint64_t, DestAgg> dest_agg_;
  bool skip_redundant_resolves_ = true;
  // Frame and GPU times of the current stats window, for percentiles.
  std::vector<float> frame_ms_hist_, gpu_ms_hist_;
};

}  // namespace carbon::gpu
