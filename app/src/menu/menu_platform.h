// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: what the game menu asks of the console, apart because switch.h's types clash with the SDK's.
#pragma once

#include <string>

// The console's language as a row of game_menu_text.h (0, English, for one the menu does not have).
int ConsoleMenuLanguage();

// The four-core mode (nfsmw-nx's, from banjo-nx, blur-nx and tekken6-nx): Horizon gives a program the cores its NPDM
// names, normally three. For the HOME Menu forwarder that started the game, an NPDM with all four is written to
// sdmc:/atmosphere/contents/<its id>/exefs/main.npdm, or that same file is removed; the forwarder's next start takes it.
// Nothing is written for a game's own id (title takeover) or for a process that already has four cores.
enum class FourCores {
  kAlready,       // four cores now, and no file of ours: nothing to do
  kNotForwarder,  // title takeover or the album: nothing can be written
  kInPlace,       // the file is there already
  kWritten,       // four cores from the next start
  kRemoved,       // the forwarder's own number of cores from the next start
  kNothing,       // off, and no file of ours
  kFailed,        // the SD card
};
FourCores ApplyFourCoreMode(bool on, std::string& path);
bool StartedFromForwarder();
int ProcessCores();
