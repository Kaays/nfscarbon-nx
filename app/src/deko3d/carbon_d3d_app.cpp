// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: the deko3d renderer's start and stop from the app (carbon_d3d_app.h). After nfsmw-nx's
// nfsmw_deko3d_d3d.cpp (StevensND, GPL-3.0): the engine's own entry points (renut_engine/gpu/overlay/app_integration.h).
#include "carbon_d3d_app.h"

#include <rex/logging.h>
#include <rex/ui/imgui_drawer.h>
#include <rex/ui/immediate_drawer.h>
#include <rex/ui/windowed_app_context.h>

#include "renut_engine/gpu/overlay/app_integration.h"
#include "renut_engine/gpu/render/pipeline.h"

namespace nfscarbon::deko3d_app {

std::unique_ptr<rex::ui::ImmediateDrawer> CreateDrawer() { return renut::gpu::CreateOverlayDrawer(); }

bool Start(rex::ui::WindowedAppContext& app_context, std::function<rex::ui::ImGuiDrawer*()> imgui_drawer) {
  REXLOG_INFO("[deko3d_d3d] Starting the deko3d renderer at Direct3D level");
  return renut::gpu::StartRenderer(app_context, std::move(imgui_drawer));
}

void Resize() { renut::gpu::OnWindowResized(); }

void Stop() { renut::gpu::ShutdownRenderer(); }

bool Preparing(unsigned& done, unsigned& total) {
  const auto& progress = renut::gpu::PipelinePreparation();
  done = progress.done.load(std::memory_order_relaxed);
  total = progress.total.load(std::memory_order_relaxed);
  return progress.active.load(std::memory_order_acquire);
}

}  // namespace nfscarbon::deko3d_app
