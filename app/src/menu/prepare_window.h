// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: the window of a version's first start: the game's shaders being compiled, before the game runs
// (app/renut/renut_engine/gpu/render/pipeline.h, PrepareProgress).
#pragma once

#include <functional>
#include <string>

namespace rex::ui {
class ImGuiDialog;
class ImGuiDrawer;
}  // namespace rex::ui

namespace nfscarbon::menu {

rex::ui::ImGuiDialog* CreatePrepareWindow(rex::ui::ImGuiDrawer* drawer, std::function<int()> language);
// Every text, for the menu's font.
std::string PrepareTexts();

}  // namespace nfscarbon::menu
