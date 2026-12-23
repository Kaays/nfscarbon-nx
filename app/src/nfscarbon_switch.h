// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: platform settings of the Switch port (nfscarbon_switch.cpp).
#pragma once

namespace nfscarbon::switch_port {

// True: the deko3d renderer is the only one (nfscarbon_switch.cpp says why it is still asked).
bool Deko3dRendererActive();

// nvdrv transfer memory, GPU clock profile and console overlays. Call from OnPostInitLogging: the toml has been read
// and the renderer is created later (OnFinalizePaths).
void ApplyEarlySettings();

}  // namespace nfscarbon::switch_port
