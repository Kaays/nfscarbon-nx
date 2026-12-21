// Carbon native renderer: direct construction, for builds that link the
// renderer into the executable instead of loading it as a GPU plugin (Switch).
#pragma once

#include <memory>

#include <rex/system/interfaces/graphics.h>

namespace carbon::gpu {

// The same graphics system rex_gpu_create returns from the plugin. guest_only: neither a Vulkan device, a presenter nor
// a command processor, only what the game's D3D needs of the GPU besides drawing (the MMIO registers and the vblank
// interrupt): the deko3d renderer at Direct3D level draws and presents (nfscarbon_renderer = "deko3d").
std::unique_ptr<rex::system::IGraphicsSystem> CreateGpuSystem(bool guest_only = false);

}  // namespace carbon::gpu
