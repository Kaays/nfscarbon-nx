// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: Carbon's settings in the game menu (game_menu.h). The left stick's rows are nfsmw-nx's
// (app/src/nfsmw/nfsmw_menu_base.cpp, StevensND, GPL-3.0; their response RandomTask-1's).
#include "carbon_menu.h"

#include <rex/cvar.h>
#include <rex/logging.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "carbon_menu_text.h"
#include "carbon_update.h"
#include "prepare_window.h"
#include "game_menu.h"
#include "menu_platform.h"

REXCVAR_DEFINE_BOOL(four_core_mode, false, "Carbon",
                    "The game on all four CPU cores: started from a HOME Menu forwarder, its NPDM is replaced in "
                    "atmosphere/contents (from the forwarder's next start). false: that file is removed again. A "
                    "forwarder made with four cores needs neither");

namespace nfscarbon::menu {
namespace {

using Row = blur::GameMenuDialog::Setting;
using Choice = blur::GameMenuDialog::Choice;

Choice Number(std::string label, const std::string& value) { return {std::move(label), value, value}; }
Choice Text(std::string label, const std::string& value) { return {std::move(label), value, "\"" + value + "\""}; }

int Language(int row) { return row >= 0 && row < blur::kMenuLanguages ? row : 0; }

Row MakeRow(std::string label, std::string key, std::string help, std::vector<Choice> choices, int default_choice,
            bool always_in_file = true) {
  Row r;
  r.label = std::move(label);
  r.key = std::move(key);
  r.help = std::move(help);
  r.choices = std::move(choices);
  r.default_choice = default_choice;
  r.always_in_file = always_in_file;
  return r;
}

std::vector<Choice> OnOff() {
  return {Number(blur::GameMenuText(blur::C_ON), "true"), Number(blur::GameMenuText(blur::C_OFF), "false")};
}

// ---- The left stick -------------------------------------------------------------------------------------------------
// One row with three values that moves the four input_left_stick_* keys, which show below with "Custom".

Row StickNumber(const char* label, const char* key, const char* help, double low, double high, double step, double def) {
  Row r;
  r.label = std::string("    ") + label;
  r.key = key;
  r.help = help;
  r.always_in_file = false;
  r.no_wrap = true;
  const int n = int((high - low) / step + 0.5) + 1;
  for (int i = 0; i < n; ++i) {
    char t[16];
    std::snprintf(t, sizeof(t), "%.2f", low + i * step);
    r.choices.push_back({t, t, t});
  }
  r.default_choice = int((def - low) / step + 0.5);
  return r;
}

void AddStickRows(std::vector<Row>& rows, int l) {
  if (!rex::cvar::GetFlagInfo("input_left_stick_deadzone")) {
    return;
  }
  std::vector<Row> stick;
  Row s;
  s.label = kStick[l];
  s.key = "#stick";
  s.help = kStickOriginalHelp[l];
  s.choices = {{kOriginal[l], "", ""}, {kHigh[l], "", ""}, {kCustom[l], "", ""}};
  s.choice_help = {kStickOriginalHelp[l], kStickHighHelp[l], kStickCustomHelp[l]};
  s.presets = {{"0.00", "0.00", "0.00", "1.00"}, {"0.06", "0.22", "0.00", "1.00"}, {}};
  s.default_choice = 0;
  stick.push_back(std::move(s));
  stick.push_back(StickNumber(kDeadZone[l], "input_left_stick_deadzone", kDeadZoneHelp[l], 0.0, 0.5, 0.01, 0.0));
  stick.push_back(
      StickNumber(kAntiDeadZone[l], "input_left_stick_anti_deadzone", kAntiDeadZoneHelp[l], 0.0, 0.9, 0.01, 0.0));
  stick.push_back(
      StickNumber(kOuterDeadZone[l], "input_left_stick_outer_deadzone", kOuterDeadZoneHelp[l], 0.0, 0.5, 0.01, 0.0));
  stick.push_back(StickNumber(kCurve[l], "input_left_stick_curve", kCurveHelp[l], 0.2, 4.0, 0.05, 1.0));
  const auto at = std::find_if(rows.begin(), rows.end(), [](const Row& r) { return r.key == "input_menu_combo"; });
  rows.insert(at, std::make_move_iterator(stick.begin()), std::make_move_iterator(stick.end()));
}

// ---- The Settings tab -----------------------------------------------------------------------------------------------

void SettingsRows(std::vector<Row>& rows, int language_row, const std::string&) {
  const int l = Language(language_row);
  for (Row& r : rows) {
    if (r.key == "menu_language") {
      r.help = kLanguageHelp[l];
    } else if (r.key == "four_core_mode") {
      char now[128];
      std::snprintf(now, sizeof(now), kCoresNow[l], ProcessCores());
      r.help += std::string(" ") + now;
      if (ProcessCores() < 4 && !StartedFromForwarder()) {
        r.help += std::string(" ") + kCoresTitle[l];
      }
    }
  }
  const auto after = [&rows](const char* key, Row row) {
    const auto at = std::find_if(rows.begin(), rows.end(), [key](const Row& r) { return r.key == key; });
    rows.insert(at == rows.end() ? at : at + 1, std::move(row));
  };
  Row clock = MakeRow(kGpuClock[l], "nfscarbon_switch_gpu_mhz", kGpuClockHelp[l],
                      {Number("460 MHz", "460"), Number(std::string(blur::GameMenuText(blur::C_SYSTEM)) + " (307 MHz)", "0")}, 0);
  clock.restart = true;
  after("four_core_mode", std::move(clock));
  after("nfscarbon_switch_gpu_mhz", MakeRow(kFlash[l], "nfscarbon_headlight_hold", kFlashHelp[l], OnOff(), 0));
  after("input_joycon_sideways",
        MakeRow(kOwnPlayer[l], "input_console_own_player", kOwnPlayerHelp[l], OnOff(), 1, false));
  AddStickRows(rows, l);
}

// ---- The Picture tab ------------------------------------------------------------------------------------------------

std::string PictureRows(std::vector<Row>& rows, int language_row) {
  using blur::GameMenuText;
  const int l = Language(language_row);
  const auto smoothing = [] {
    return std::vector<Choice>{Text(GameMenuText(blur::C_OFF), "Off"), Text("SMAA", "SMAA"), Text("FXAA", "FXAA")};
  };
  std::vector<Choice> handheld, docked;
  for (const auto& [name, height] : {std::pair{"960x540", "540"}, std::pair{"1024x576", "576"},
                                     std::pair{"1088x612", "612"}, std::pair{"1152x648", "648"},
                                     std::pair{"1216x684", "684"}, std::pair{"1280x720", "720"}}) {
    handheld.push_back(Number(name, height));
  }
  for (const auto& [name, height] : {std::pair{"1280x720", "720"}, std::pair{"1408x792", "792"},
                                     std::pair{"1536x864", "864"}, std::pair{"1600x900", "900"},
                                     std::pair{"1728x972", "972"}, std::pair{"1920x1080", "1080"}}) {
    docked.push_back(Number(name, height));
  }
  const auto dynamic_help = [](int id, const char* low, const char* high) {
    char text[640];
    std::snprintf(text, sizeof(text), GameMenuText(id), std::atoi(rex::cvar::GetFlagByName(low).c_str()),
                  std::atoi(rex::cvar::GetFlagByName(high).c_str()));
    return std::string(text);
  };
  Row size = MakeRow(GameMenuText(blur::T_HANDHELD), "banjo_renut_render_height_handheld",
                     GameMenuText(blur::H_HANDHELD), std::move(handheld), 5, false);
  size.apply_on_close = true;  // the render targets are made anew: once, when the menu closes
  rows.push_back(std::move(size));
  size = MakeRow(GameMenuText(blur::T_DYN_HANDHELD), "banjo_renut_dynamic_resolution_handheld",
                 dynamic_help(blur::H_DYN_HANDHELD, "banjo_renut_dynamic_handheld_low", "banjo_renut_dynamic_handheld_high"),
                 OnOff(), 1, false);
  size.apply_on_close = true;
  rows.push_back(std::move(size));
  size = MakeRow(GameMenuText(blur::T_DOCKED), "banjo_renut_render_height_docked", GameMenuText(blur::H_DOCKED),
                 std::move(docked), 0, false);
  size.apply_on_close = true;
  rows.push_back(std::move(size));
  size = MakeRow(GameMenuText(blur::T_DYN_DOCKED), "banjo_renut_dynamic_resolution_docked",
                 dynamic_help(blur::H_DYN_DOCKED, "banjo_renut_dynamic_docked_low", "banjo_renut_dynamic_docked_high"),
                 OnOff(), 1, false);
  size.apply_on_close = true;
  rows.push_back(std::move(size));
  rows.push_back(MakeRow(GameMenuText(blur::T_AA_HANDHELD), "renut_aa_handheld", GameMenuText(blur::H_AA_HANDHELD),
                         smoothing(), 0, false));
  rows.push_back(MakeRow(GameMenuText(blur::T_AA_DOCKED), "renut_aa_docked", GameMenuText(blur::H_AA_DOCKED),
                         smoothing(), 0, false));
  rows.push_back(MakeRow(kBlur[l], "carbon_gpu_motion_blur", kBlurHelp[l], OnOff(), 0, false));
  // Frame generation (renut_engine/gpu/backend/lsfg_present.cpp), off by default; it needs the player's own shader files.
  rows.push_back(MakeRow(GameMenuText(blur::T_LSFG), "renut_lsfg_mode", GameMenuText(blur::H_LSFG),
                         {Number(GameMenuText(blur::C_OFF), "0"), Number("30 x2", "1"), Number("25 x2", "2"),
                          Number("20 x2", "3")},
                         0, false));
  rows.push_back(MakeRow(GameMenuText(blur::T_LSFGQ), "renut_lsfg_performance", GameMenuText(blur::H_LSFGQ),
                         {Number(GameMenuText(blur::C_LSFG_PERF), "true"), Number(GameMenuText(blur::C_LSFG_QUAL), "false")},
                         0, false));
  rows.push_back(MakeRow(GameMenuText(blur::T_UPSCALE), "banjo_renut_upscale_filter", GameMenuText(blur::H_UPSCALE),
                         {Number("Nearest", "3"), Number("Bilinear", "0"), Number("FSR Full", "2"),
                          Number("FSR Lite", "5"), Number("MAKO", "6")},
                         1, false));
  {
    std::vector<Choice> tenths;
    for (int t = 0; t <= 10; ++t) {
      const std::string v = t == 10 ? "1.0" : "0." + std::to_string(t);
      tenths.push_back(Number(v, v));
    }
    rows.push_back(MakeRow(GameMenuText(blur::T_MAKO_SHARP), "renut_mako_sharpness", GameMenuText(blur::H_MAKO_SHARP),
                           std::move(tenths), 8, false));
  }
  rows.push_back(MakeRow(kAniso[l], "renut_anisotropic_filtering", kAnisoHelp[l],
                         {Text(kOriginal[l], "Game"), Text("2x", "2x"), Text("4x", "4x"), Text("8x", "8x"),
                          Text("16x", "16x")},
                         0, false));
  {
    std::vector<Choice> detail;
    for (int p = 100; p >= 50; p -= 10) {
      const std::string v = p == 100 ? "1.0" : "0." + std::to_string(p / 10);
      detail.push_back(Number(std::to_string(p) + " %", v));
    }
    rows.push_back(MakeRow(kDetail[l], "nfscarbon_lod_bias", kDetailHelp[l], std::move(detail), 4));  // 60 %
  }
  {
    std::vector<Choice> steps;
    for (int b = -5; b <= 3; ++b) {
      steps.push_back(Number(b > 0 ? "+" + std::to_string(b) : std::to_string(b), std::to_string(b)));
    }
    rows.push_back(MakeRow(GameMenuText(blur::T_BRIGHTNESS), "ssasr_brightness", GameMenuText(blur::H_BRIGHTNESS),
                           std::move(steps), 5, false));
  }
  std::erase_if(rows, [](const Row& r) { return !rex::cvar::GetFlagInfo(r.key); });
  return kPicture[l];
}

// ---- Values ---------------------------------------------------------------------------------------------------------

// What the menu shows for a key whose own text is something else.
bool Raw(const std::string& key, std::string& raw) {
  if (key == "four_core_mode") {
    // Never set by the player: what the forwarder gives.
    raw = rex::cvar::GetFlagSource(key) == rex::cvar::Source::kDefault ? (ProcessCores() >= 4 ? "true" : "false")
                                                                       : rex::cvar::GetFlagByName(key);
    return true;
  }
  if (key == "nfscarbon_lod_bias") {
    char text[16];
    const double v = std::strtod(rex::cvar::GetFlagByName(key).c_str(), nullptr);
    std::snprintf(text, sizeof(text), "%.1f", v);
    if (std::abs(std::strtod(text, nullptr) - v) > 1e-6) {
      std::snprintf(text, sizeof(text), "%.2f", v);
    }
    raw = text;
    return true;
  }
  return false;
}

// The TV's swapchain, HUD and text at 1080p when the 3D image is (or may go) above 720 lines there; else all at 720,
// which the console scales.
void FollowDockedHeight() {
  const int height = std::atoi(rex::cvar::GetFlagByName("banjo_renut_render_height_docked").c_str());
  const bool dynamic = rex::cvar::GetFlagByName("banjo_renut_dynamic_resolution_docked") == "true";
  rex::cvar::SetFlagByName("banjo_renut_display_height_docked", height > 720 || dynamic ? "1080" : "720");
}

void Applied(const std::string& key, const std::string&) {
  if (key == "banjo_renut_render_height_docked" || key == "banjo_renut_dynamic_resolution_docked") {
    FollowDockedHeight();
  }
}

void FourCoreMode(bool on) {
  std::string path;
  switch (ApplyFourCoreMode(on, path)) {
    case FourCores::kAlready:
      REXLOG_INFO("[four cores] the forwarder already asks for them ({} now): nothing written", ProcessCores());
      break;
    case FourCores::kNotForwarder:
      REXLOG_INFO("[four cores] not started from a forwarder ({} cores now): nothing can be written", ProcessCores());
      break;
    case FourCores::kInPlace:
      REXLOG_INFO("[four cores] in place: {} ({} cores now)", path, ProcessCores());
      break;
    case FourCores::kWritten:
      REXLOG_INFO("[four cores] written: {} (from the forwarder's next start; {} cores now)", path, ProcessCores());
      break;
    case FourCores::kRemoved:
      REXLOG_INFO("[four cores] removed: {} (from the forwarder's next start)", path);
      break;
    case FourCores::kNothing:
      break;
    case FourCores::kFailed:
      REXLOG_WARN("[four cores] {} could not be {}", path, on ? "written" : "removed");
      break;
  }
}

void Saved(const std::string& key, const std::string& toml) {
  if (key == "four_core_mode") {
    FourCoreMode(toml == "true");
  }
}

void SetUnlessGiven(const char* key, const char* value) {
  if (rex::cvar::GetFlagInfo(key) && rex::cvar::GetFlagSource(key) == rex::cvar::Source::kDefault) {
    rex::cvar::SetFlagByName(key, value);
  }
}

}  // namespace

void PrepareSettings() {
  // The pixel shader that draws the finished 1280x720 picture right before the HUD: the engine's smoothing runs after it,
  // and frames that have it are drawn at the menu's resolution (docs/deko3d-port.md, Settings).
  SetUnlessGiven("banjo_renut_smaa_after_ps", "12BA66BD88654AD6");
  // The game's own picture until the player asks for something else.
  SetUnlessGiven("renut_aa_handheld", "Off");
  SetUnlessGiven("renut_aa_docked", "Off");
  SetUnlessGiven("banjo_renut_render_height_handheld", "720");
  SetUnlessGiven("banjo_renut_render_height_docked", "720");
  SetUnlessGiven("banjo_renut_dynamic_resolution_docked", "false");  // the engine's default is 972 to 1080 lines
  if (rex::cvar::GetFlagSource("banjo_renut_display_height_docked") == rex::cvar::Source::kDefault) {
    FollowDockedHeight();
  }
  if (REXCVAR_GET(four_core_mode)) {
    FourCoreMode(true);
  }
}

void Prepare() {
  std::string texts;
  for (int l = 0; l < blur::kMenuLanguages; ++l) {
    for (const auto* t :
         {&kPicture, &kOriginal, &kStick, &kHigh, &kCustom, &kStickOriginalHelp, &kStickHighHelp, &kStickCustomHelp,
          &kDeadZone, &kAntiDeadZone, &kOuterDeadZone, &kCurve, &kDeadZoneHelp, &kAntiDeadZoneHelp, &kOuterDeadZoneHelp,
          &kCurveHelp, &kLanguageHelp, &kDetail, &kDetailHelp, &kAniso, &kAnisoHelp, &kFlash, &kFlashHelp, &kGpuClock,
          &kGpuClockHelp, &kCoresNow, &kCoresTitle, &kOwnPlayer, &kOwnPlayerHelp, &kBlur, &kBlurHelp}) {
      texts += (*t)[l];
    }
  }
  texts += nfscarbon::update::Texts();
  texts += PrepareTexts();
  blur::SetGameMenuExtraText(std::move(texts));
  blur::SetGameMenuRows(SettingsRows);
  blur::SetGameMenuPictureRows(PictureRows);
  blur::SetGameMenuRaw(Raw);
  blur::SetGameMenuApplied(Applied, Saved);
}

}  // namespace nfscarbon::menu
