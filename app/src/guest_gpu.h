// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: what the game's Direct3D needs of the Xbox 360's GPU besides drawing (guest_gpu.cpp).
#pragma once

#include <memory>

#include <rex/system/interfaces/graphics.h>

namespace nfscarbon {

// The graphics system for RuntimeConfig::graphics: the GPU's registers and the vblank interrupt, with no presenter. The
// deko3d renderer draws and presents (src/deko3d).
std::unique_ptr<rex::system::IGraphicsSystem> CreateGuestGpu();

}  // namespace nfscarbon
