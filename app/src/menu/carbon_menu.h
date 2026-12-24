// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: Carbon's settings in the game menu (game_menu.h).
#pragma once

namespace nfscarbon::menu {

// After nfscarbon.toml has been read: this port's defaults for the engine's picture settings, and the four-core file.
void PrepareSettings();

// Before the menu's fonts are made (OnConfigureFonts): Carbon's rows, and their characters for the fonts.
void Prepare();

}  // namespace nfscarbon::menu
