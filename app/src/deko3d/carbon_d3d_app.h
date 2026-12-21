// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: the deko3d renderer at Direct3D level, from the app's side (src/nfscarbon_app.h). After nfsmw-nx's
// nfsmw_deko3d_d3d_app.h (StevensND, GPL-3.0). Only in builds with the renderer (NFSCARBON_DEKO3D_LAYER).
#pragma once

#include <functional>
#include <memory>

namespace rex::ui {
class ImGuiDrawer;
class ImmediateDrawer;
class WindowedAppContext;
}  // namespace rex::ui

namespace nfscarbon::deko3d_app {

// The engine's drawer for the SDK's menus and overlays (the SDK's presenter-less mode).
std::unique_ptr<rex::ui::ImmediateDrawer> CreateDrawer();
// The engine's graphics device, window and render thread (before the game starts).
bool Start(rex::ui::WindowedAppContext& app_context, std::function<rex::ui::ImGuiDrawer*()> imgui_drawer);
void Resize();
void Stop();

}  // namespace nfscarbon::deko3d_app
