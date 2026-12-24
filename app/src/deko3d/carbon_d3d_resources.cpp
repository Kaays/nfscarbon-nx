// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: the shaders, vertex declarations and resources of Carbon's D3D, for the deko3d renderer at Direct3D
// level. Based on nfsmw-nx's src/nfsmw_motor/shaders.cpp and recursos.cpp (StevensND, GPL-3.0), at Carbon's addresses
// and with Carbon's objects (XDK 2.0.4011), read in its code on 2026-12-21:
//   - CreatePixelShader 826E5498 / CreateVertexShader 826E5900 (const DWORD *pFunction r3, returns the object): the
//     container is contiguous at r3 (flags +0, virtual size +4, physical size +8; bit 0 of the flags set for vertex
//     shaders); the original copies the virtual part into the object (+0x28 / +0x368) and the physical part, from
//     r3 + virtual size, into physical memory. The host side is registered by the object's address with the container
//     (the cache's key is the container's hash, as the installer's translation computes it).
//   - CreateVertexDeclaration 826E5D38 (const D3DVERTEXELEMENT9 *r3): an object of 0x38 + 12 n bytes: +0x18 the element
//     count n (every element before Stream 0xFF), +0x1C the highest stream, +0x20..+0x2F a byte a stream, +0x34 the
//     elements.
//   - D3DResource_Destroy 826DCCB8 (resource r3): the host side of a surface, texture or shader at that address is
//     released behind the work that uses it, then the original runs.
//   - Direct3D_CreateDevice 826E0328 (adapter r3, type r4, window r5, flags r6, parameters r7, device out r8; the trace
//     saw (0, 1, 0, 1, parameters, pointer) once at boot): the engine is told the guest's device (Video::SetGuestDevice).
//   - The inner unlock 826DD0B8 (resource r3, base data r4, mip data r5; D3DTexture_UnlockRect 826E2F90 jumps here with
//     the texture): the host's texture is uploaded again at its next use.
#include <atomic>
#include <memory>
#include <unordered_map>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>
#include <xxhash.h>

#include "carbon_d3d.h"
#include "renut_engine/gpu/backend/render_thread.h"
#include "renut_engine/gpu/backend/video.h"
#include "renut_engine/gpu/guest/resources.h"
#include "renut_engine/gpu/render/draw.h"
#include "renut_engine/gpu/render/pipeline.h"
#include "renut_engine/gpu/render/surfaces.h"
#include "renut_engine/gpu/render/texture_layout.h"
#include "renut_engine/gpu/render/textures.h"
#include "renut_engine/gpu/render/vertex_format.h"

using namespace renut::gpu;

namespace {

// Carbon's containers have the newer form (0x102A11xx, as the base's), not Most Wanted's 2005 one (0x102A0E0x).
constexpr u32 kShaderContainerFlags = 0x102A1100u;

constexpr u32 kDeclarationCount = 0x18;
constexpr u32 kDeclarationElements = 0x34;
constexpr u32 kDeclarationMaxElements = 64;

// The game's declarations, by the object's address. Render thread (State().mutex).
std::unordered_map<u32, std::unique_ptr<VertexDeclarationRecord>> g_game_declarations;

// The host side of a shader the game has just made in `object` from the container at `container_va`.
void RegisterShader(u32 object, u32 container_va, bool pixel) {
  if (!object) return;
  const auto *container = GuestPtr<const uint8_t>(container_va);
  const auto *header = GuestPtr<const d3d::ShaderContainer>(container_va);
  if (!container || !header) return;
  const u32 flags = header->flags;
  const u32 virtual_size = header->virtualSize;
  const u32 physical_size = header->physicalSize;
  if ((flags & 0xFFFFFF00u) != kShaderContainerFlags || ((flags & 1) != 0) == pixel ||
      virtual_size < sizeof(d3d::ShaderContainer) || virtual_size > 0x10000 || physical_size == 0 ||
      physical_size > 0x100000) {
    static std::atomic<uint32_t> noted{0};
    if (noted.fetch_add(1) < 16)
      REXLOG_ERROR("[deko3d_d3d] Create{}Shader {:08X}: no container of this XDK at {:08X} (flags {:08X})",
                   pixel ? "Pixel" : "Vertex", object, container_va, flags);
    return;
  }
  // The same key as the engine's (HashShaderContainer): the whole container.
  if (pixel) nfscarbon::d3d::NotePixelShader(object, XXH3_64bits(container, size_t(virtual_size) + physical_size));
  RegisterGuestShaderContainer(object, container, pixel);
}

void RegisterDeclaration(u32 object) {
  const auto *bytes = GuestPtr<const u8>(object);
  if (!bytes) return;
  const u32 count = *reinterpret_cast<const be_u32 *>(bytes + kDeclarationCount);
  if (count > kDeclarationMaxElements) {
    REXLOG_ERROR("[deko3d_d3d] vertex declaration {:08X} with {} elements", object, count);
    return;
  }
  auto declaration = std::make_shared<VertexDeclarationRecord>();
  declaration->self_va = object;
  const auto *elements = reinterpret_cast<const GuestVertexElement *>(bytes + kDeclarationElements);
  // An unused element is skipped; it does not end the list (the object has no D3DDECL_END).
  for (u32 i = 0; i < count; ++i) {
    if (u32(elements[i].Stream) == 0xFF || u32(elements[i].Type) == kDeclTypeUnused) continue;
    declaration->elements.push_back(elements[i]);
  }
  BuildDeclarationLayout(*declaration);
  render_thread::Queue([object, declaration] {
    ForgetVertexDeclarationLocked(object);
    auto &record = g_game_declarations[object];
    // The fast path may hold the earlier record.
    if (record) InvalidateFastDrawForRecordLocked(record.get());
    record = std::make_unique<VertexDeclarationRecord>(std::move(*declaration));
  });
}

}  // namespace

namespace renut::gpu {

// The game's declaration at `va` (render/draw.cpp, GuestDeclarationLocked). State().mutex.
const VertexDeclarationRecord *FindVertexDeclarationLocked(u32 va) {
  auto it = g_game_declarations.find(va);
  return it != g_game_declarations.end() ? it->second.get() : nullptr;
}

}  // namespace renut::gpu

using namespace nfscarbon::d3d;

extern "C" void __imp__sub_826E5498(PPCContext &__restrict ctx, uint8_t *base);
extern "C" void __imp__sub_826E5900(PPCContext &__restrict ctx, uint8_t *base);
extern "C" void __imp__sub_826E5D38(PPCContext &__restrict ctx, uint8_t *base);
extern "C" void __imp__sub_826DCCB8(PPCContext &__restrict ctx, uint8_t *base);
extern "C" void __imp__sub_826DD0B8(PPCContext &__restrict ctx, uint8_t *base);
extern "C" void __imp__sub_826E0328(PPCContext &__restrict ctx, uint8_t *base);

// HRESULT Direct3D_CreateDevice(..., D3DDevice **ppReturnedDeviceInterface r8) [826E0328]: with the guest's device
// known, the SDK's menus present only when the game stops presenting (as nfsmw-nx's dispositivo.cpp).
extern "C" REX_FUNC(sub_826E0328) {
  const u32 out = ctx.r8.u32;
  // The first start of a version: the game waits here, before its first frame, until its shaders are compiled
  // (render/pipeline.h; app/src/menu/prepare_window.cpp shows how far it is).
  renut::gpu::WaitForPreparedPipelines();
  __imp__sub_826E0328(ctx, base);
  if (!Active() || !out) return;
  if (const auto *p = GuestPtr<const be_u32>(out)) {
    if (const u32 dev = *p) {
      REXLOG_INFO("[deko3d_d3d] Direct3D device at {:08X}", dev);
      Video::SetGuestDevice(dev);
    }
  }
}

// D3DPixelShader *CreatePixelShader(const DWORD *pFunction) [826E5498]
extern "C" REX_FUNC(sub_826E5498) {
  const u32 container = ctx.r3.u32;
  __imp__sub_826E5498(ctx, base);
  if (Active()) RegisterShader(ctx.r3.u32, container, true);
}

// D3DVertexShader *CreateVertexShader(const DWORD *pFunction) [826E5900]
extern "C" REX_FUNC(sub_826E5900) {
  const u32 container = ctx.r3.u32;
  __imp__sub_826E5900(ctx, base);
  if (Active()) RegisterShader(ctx.r3.u32, container, false);
}

// D3DVertexDeclaration *CreateVertexDeclaration(const D3DVERTEXELEMENT9 *pVertexElements) [826E5D38]
extern "C" REX_FUNC(sub_826E5D38) {
  __imp__sub_826E5D38(ctx, base);
  if (Active()) RegisterDeclaration(ctx.r3.u32);
}

// void D3DResource_Destroy(D3DResource *pThis) [826DCCB8]: its host side goes behind the work that already uses it;
// then the original, which waits for the resource's fence (completed by the render thread) and frees its memory.
extern "C" REX_FUNC(sub_826DCCB8) {
  const u32 resource = ctx.r3.u32;
  if (Active() && resource) {
    render_thread::Queue([resource] {
      ReleaseHostSurfaceLocked(resource);
      ReleaseHostTextureLocked(resource);
      ReleaseGuestShaderLocked(resource);
    });
  }
  __imp__sub_826DCCB8(ctx, base);
}

// The inner unlock (D3DResource r3, base data r4, mip data r5) [826DD0B8]: the writes between Lock and Unlock have
// ended. A texture's written ranges are noted (its next check hashes it whole), and the mark goes to the render thread
// in order with the draws (MarkTextureUnlockedLocked).
extern "C" REX_FUNC(sub_826DD0B8) {
  const u32 resource = ctx.r3.u32;
  __imp__sub_826DD0B8(ctx, base);
  if (!Active() || !resource) return;
  const auto *r = GuestPtr<const d3d::Resource>(resource);
  if (r && (u32(r->Common) & d3d::kCommonTypeMask) == u32(d3d::ResourceType::Texture)) {
    const TextureFetch fetch = TextureFetch::FromHeader(GuestPtr<const d3d::BaseTexture>(resource)->Format);
    if (fetch.IsTexture()) {
      u32 base_bytes = 0, mip_bytes = 0;
      GetTextureDataSizes(fetch, base_bytes, mip_bytes);
      if (fetch.BasePage() && base_bytes) NoteTextureLockRange(resource, fetch.BasePage() << 12, base_bytes);
      if (fetch.MipPage() && mip_bytes) NoteTextureLockRange(resource, fetch.MipPage() << 12, mip_bytes);
    }
  }
  NoteTextureUnlockRange(resource);
  render_thread::Queue([resource] { MarkTextureUnlockedLocked(resource); });
}
