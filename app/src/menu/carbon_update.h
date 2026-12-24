// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: the new version's notice and the update from the console (L + R + D-pad down). After nfsmw-nx's
// (app/src/nfsmw/nfsmw_actualizacion.cpp, StevensND, GPL-3.0).
#pragma once

#include <filesystem>
#include <functional>
#include <string>

namespace rex::ui {
class ImGuiDialog;
class ImGuiDrawer;
}  // namespace rex::ui

namespace nfscarbon::update {

// The window (notice, card, download and end), and the thread that asks for the new version. language: the row of
// game_menu_text.h; close_game: closes the game.
rex::ui::ImGuiDialog* CreateDialog(rex::ui::ImGuiDrawer* drawer, std::filesystem::path config,
                                   std::function<int()> language, std::function<void()> close_game);

// Every text, for the menu's font.
std::string Texts();

// carbon_update_toml.cpp, without dependencies:
// The new version's toml with what the player had changed in theirs. reference: the toml the installed version shipped
// with (inside the NRO).
std::string MergeToml(const std::string& fresh, const std::string& installed, const std::string& reference);
// true when a is later than b ("1.10.0" > "1.9.2"; a leading "v" does not count). false for anything that is not a
// version.
bool LaterVersion(const std::string& a, const std::string& b);

}  // namespace nfscarbon::update
