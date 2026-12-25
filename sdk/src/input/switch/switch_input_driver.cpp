/**
 * @file        input/switch/switch_input_driver.cpp
 * @brief       Input driver for Nintendo Switch pads through libnx HID
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include <rex/input/switch/switch_input_driver.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <tuple>
#include <utility>

#include <rex/chrono/clock.h>
#include <rex/cvar.h>
#include <rex/input/right_stick_throttle_rule.h>
#include <rex/logging.h>
#include <rex/ui/imgui_dialog.h>
#include <rex/ui/keybinds.h>
#include <rex/ui/ui_event.h>
#include <rex/ui/virtual_key.h>

#include <switch.h>

// Face buttons (1.0.1). By default each Switch button acts as the Xbox 360 button with the same
// letter: A accepts and B goes back, as in other Switch games. With true they go by position, as on
// an Xbox pad: the bottom one (B on the Switch) acts as A, the mapping of 1.0.0. It applies at once;
// the settings menu reads it too (window_switch.cpp).
REXCVAR_DEFINE_BOOL(input_xbox_layout, false, "Input",
                    "Face buttons by position, as on an Xbox pad (the bottom button, B, acts as A). "
                    "false = by letter: A accepts and B goes back");

// From nfsmw-nx's driver (StevensND; banjo-nx, sa2-nx, blur-nx and pgr3-nx before it), for the game menu.
// Remapping, per player: which Switch buttons press each Xbox 360 button. Empty = the default (the layout above for
// A/B/X/Y; for the rest, the button in the same place). A comma-separated list of: A B X Y L R ZL ZR PLUS MINUS LSTICK
// RSTICK UP DOWN LEFT RIGHT SL SR, or NONE.
#define REX_INPUT_MAP_CVARS(P, WHO)                                                                                 \
  REXCVAR_DEFINE_STRING(input_##P##_a, "", "Input", WHO ": Switch buttons for the Xbox A button (empty = default)"); \
  REXCVAR_DEFINE_STRING(input_##P##_b, "", "Input", WHO ": Switch buttons for the Xbox B button");                  \
  REXCVAR_DEFINE_STRING(input_##P##_x, "", "Input", WHO ": Switch buttons for the Xbox X button");                  \
  REXCVAR_DEFINE_STRING(input_##P##_y, "", "Input", WHO ": Switch buttons for the Xbox Y button");                  \
  REXCVAR_DEFINE_STRING(input_##P##_lb, "", "Input", WHO ": Switch buttons for the left bumper (default L)");       \
  REXCVAR_DEFINE_STRING(input_##P##_rb, "", "Input", WHO ": Switch buttons for the right bumper (default R)");      \
  REXCVAR_DEFINE_STRING(input_##P##_lt, "", "Input", WHO ": Switch buttons for the left trigger (default ZL)");     \
  REXCVAR_DEFINE_STRING(input_##P##_rt, "", "Input", WHO ": Switch buttons for the right trigger (default ZR)");    \
  REXCVAR_DEFINE_STRING(input_##P##_start, "", "Input", WHO ": Switch buttons for Start (default PLUS)");           \
  REXCVAR_DEFINE_STRING(input_##P##_back, "", "Input", WHO ": Switch buttons for Back (default MINUS)");            \
  REXCVAR_DEFINE_STRING(input_##P##_ls, "", "Input", WHO ": Switch buttons for the left stick click (LSTICK)");     \
  REXCVAR_DEFINE_STRING(input_##P##_rs, "", "Input", WHO ": Switch buttons for the right stick click (RSTICK)");    \
  REXCVAR_DEFINE_STRING(input_##P##_up, "", "Input", WHO ": Switch buttons for D-pad up (default UP)");             \
  REXCVAR_DEFINE_STRING(input_##P##_down, "", "Input", WHO ": Switch buttons for D-pad down (default DOWN)");       \
  REXCVAR_DEFINE_STRING(input_##P##_left, "", "Input", WHO ": Switch buttons for D-pad left (default LEFT)");       \
  REXCVAR_DEFINE_STRING(input_##P##_right, "", "Input", WHO ": Switch buttons for D-pad right (default RIGHT)")
REX_INPUT_MAP_CVARS(p1, "Player 1");
REX_INPUT_MAP_CVARS(p2, "Player 2");
REX_INPUT_MAP_CVARS(p3, "Player 3");
REX_INPUT_MAP_CVARS(p4, "Player 4");
#undef REX_INPUT_MAP_CVARS

// The game menu's buttons (DispatchMenuShortcuts), and the gate in Poll follows them.
REXCVAR_DEFINE_STRING(input_menu_combo, "L+R+RIGHT", "Input",
                      "The Switch buttons that open the game menu, held together: two or more of A B X Y L R ZL ZR PLUS "
                      "MINUS LSTICK RSTICK UP DOWN LEFT RIGHT SL SR, joined by + (for example \"L+R+MINUS\"). A name "
                      "not known, or a single button, keeps L+R+RIGHT. While two or more of its L, R, ZL and ZR are "
                      "held, its other buttons do not reach the game");
REXCVAR_DEFINE_BOOL(input_joycon_sideways, false, "Input",
                    "Single Joy-Cons of players 2 to 4 are held sideways (face buttons, stick and SL/SR turned "
                    "accordingly)");
REXCVAR_DEFINE_BOOL(input_console_own_player, false, "Input",
                    "Handheld mode: the console's own buttons (a Switch Lite's, or attached Joy-Cons) are player 1 alone, "
                    "and the first controller connected is player 2 (the next ones 3 and 4). false: they and the first "
                    "controller are both player 1")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(input_right_stick_throttle, false, "Input",
                    "The right stick pushed right is the right trigger (RT), as far as it is pushed: all the way is the "
                    "whole trigger, halfway half (a 6 % dead zone at the centre); the game then gets no right stick. ZR "
                    "still gives the whole trigger");
// The left stick's response, for steering (RandomTask-1's, in nfsmw-nx). The game ignores the first part of the travel
// (its own dead zone) and a Switch stick travels less than an Xbox 360 one, so little is left for small corrections.
// With an anti dead zone, the smallest push past the dead zone already reaches the edge of the game's. Each axis on its
// own: the game steers with X only. All 0 and curve 1 (the default here) leave the stick as it is.
REXCVAR_DEFINE_DOUBLE(input_left_stick_deadzone, 0.0, "Input",
                      "Left stick: fraction of the travel ignored around the centre, so a resting stick sends 0")
    .range(0.0, 0.5);
REXCVAR_DEFINE_DOUBLE(input_left_stick_anti_deadzone, 0.0, "Input",
                      "Left stick: output where the travel starts, past the dead zone (about 0.2-0.24 is near the "
                      "game's own dead zone); 0 = none")
    .range(0.0, 0.9);
REXCVAR_DEFINE_DOUBLE(input_left_stick_outer_deadzone, 0.0, "Input",
                      "Left stick: fraction of the travel at the edge that already counts as fully pushed; 0 = none")
    .range(0.0, 0.5);
REXCVAR_DEFINE_DOUBLE(input_left_stick_curve, 1.0, "Input",
                      "Left stick: response curve over the travel. 1 = linear, above 1 = finer near the centre, below 1 "
                      "= quicker near the centre")
    .range(0.2, 4.0);

// L + R + Down (the app's: the new version's card), on the thread that polls the pad.
void (*rex_switch_update_combo)() = nullptr;

namespace rex::ui {
// rex/ui/overlay/debug_overlay.h (not included here because it pulls in ImGui).
bool DebugOverlayAbierto();
}  // namespace rex::ui

namespace rex::input::nx {

namespace {

constexpr int16_t kThumbThreshold = 0x4E00;
constexpr uint8_t kTriggerThreshold = 0x1F;
constexpr uint32_t kRepeatDelayMs = 400;
constexpr uint32_t kRepeatRateMs = 100;

// Low byte of a DeviceId is the slot, the upper half a per-run connection
// counter, so a pad that reconnects never gets an id it had before.
constexpr uint64_t kDeviceIdTag = 0x4E5800;  // "NX"

// Which Switch buttons press each Xbox 360 button: per player (1 to 4), one table per face-button layout
// (input_xbox_layout), that player's overrides (input_p1_* ... input_p4_*) applied to both. Built at Setup, and again
// when the game menu changes a map (RebuildButtonMaps, blur-nx 2026-11-18): under g_tables_mutex, which Poll holds
// while it copies its player's table.
struct ButtonTable {
  std::array<uint64_t, 16> buttons{};  // per XInput button bit (X_INPUT_GAMEPAD_*: bit i)
  uint64_t left_trigger = 0, right_trigger = 0;
};
std::array<std::array<ButtonTable, 2>, 4> g_tables;  // [player 1 to 4][0 by letter, 1 by position]
std::mutex g_tables_mutex;

constexpr int BitIndex(uint16_t bit) { return std::countr_zero(bit); }

// One name of input_pN_*: the Switch buttons it stands for (0 for NONE), false when unknown.
bool SwitchButtonByName(std::string name, uint64_t& out) {
  for (char& c : name) c = char(std::toupper(static_cast<unsigned char>(c)));
  static const std::pair<const char*, uint64_t> kNames[] = {
      {"A", HidNpadButton_A},          {"B", HidNpadButton_B},          {"X", HidNpadButton_X},
      {"Y", HidNpadButton_Y},          {"L", HidNpadButton_L},          {"R", HidNpadButton_R},
      {"ZL", HidNpadButton_ZL},        {"ZR", HidNpadButton_ZR},        {"PLUS", HidNpadButton_Plus},
      {"+", HidNpadButton_Plus},       {"MINUS", HidNpadButton_Minus},  {"-", HidNpadButton_Minus},
      {"LSTICK", HidNpadButton_StickL}, {"L3", HidNpadButton_StickL},  {"RSTICK", HidNpadButton_StickR},
      {"R3", HidNpadButton_StickR},    {"UP", HidNpadButton_Up},        {"DOWN", HidNpadButton_Down},
      {"LEFT", HidNpadButton_Left},    {"RIGHT", HidNpadButton_Right},  {"SL", HidNpadButton_AnySL},
      {"SR", HidNpadButton_AnySR},     {"NONE", 0},
  };
  for (const auto& [n, mask] : kNames)
    if (name == n) {
      out = mask;
      return true;
    }
  return false;
}

// "A, ZR" -> their buttons; false (and logged) when a name is unknown, then the default stays.
bool ParseButtonList(const char* cvar, const std::string& list, uint64_t& out) {
  uint64_t mask = 0;
  std::string token;
  auto flush = [&]() {
    if (token.empty()) return true;
    uint64_t m = 0;
    if (!SwitchButtonByName(token, m)) {
      REXLOG_WARN("{}: unknown Switch button \"{}\" (A B X Y L R ZL ZR PLUS MINUS LSTICK RSTICK UP DOWN LEFT RIGHT "
                  "SL SR NONE); the default is kept",
                  cvar, token);
      return false;
    }
    mask |= m;
    token.clear();
    return true;
  };
  for (char c : list) {
    if (c == ',' || c == ';' || c == '|' || c == ' ' || c == '\t') {
      if (!flush()) return false;
    } else {
      token += c;
    }
  }
  if (!flush()) return false;
  out = mask;
  return true;
}

void BuildButtonTables() {
  std::array<std::array<ButtonTable, 2>, 4> tables;  // blur-nx (2026-11-18): built aside, then swapped in
  for (auto& player : tables) {
    for (int layout = 0; layout < 2; ++layout) {
      ButtonTable& t = player[layout];
      t = {};
      const bool by_position = layout == 1;
      t.buttons[BitIndex(X_INPUT_GAMEPAD_A)] = by_position ? HidNpadButton_B : HidNpadButton_A;
      t.buttons[BitIndex(X_INPUT_GAMEPAD_B)] = by_position ? HidNpadButton_A : HidNpadButton_B;
      t.buttons[BitIndex(X_INPUT_GAMEPAD_X)] = by_position ? HidNpadButton_Y : HidNpadButton_X;
      t.buttons[BitIndex(X_INPUT_GAMEPAD_Y)] = by_position ? HidNpadButton_X : HidNpadButton_Y;
      t.buttons[BitIndex(X_INPUT_GAMEPAD_DPAD_UP)] = HidNpadButton_Up;
      t.buttons[BitIndex(X_INPUT_GAMEPAD_DPAD_DOWN)] = HidNpadButton_Down;
      t.buttons[BitIndex(X_INPUT_GAMEPAD_DPAD_LEFT)] = HidNpadButton_Left;
      t.buttons[BitIndex(X_INPUT_GAMEPAD_DPAD_RIGHT)] = HidNpadButton_Right;
      t.buttons[BitIndex(X_INPUT_GAMEPAD_START)] = HidNpadButton_Plus;
      t.buttons[BitIndex(X_INPUT_GAMEPAD_BACK)] = HidNpadButton_Minus;
      t.buttons[BitIndex(X_INPUT_GAMEPAD_LEFT_SHOULDER)] = HidNpadButton_L;
      t.buttons[BitIndex(X_INPUT_GAMEPAD_RIGHT_SHOULDER)] = HidNpadButton_R;
      t.buttons[BitIndex(X_INPUT_GAMEPAD_LEFT_THUMB)] = HidNpadButton_StickL;
      t.buttons[BitIndex(X_INPUT_GAMEPAD_RIGHT_THUMB)] = HidNpadButton_StickR;
      t.left_trigger = HidNpadButton_ZL;
      t.right_trigger = HidNpadButton_ZR;
    }
  }
  // The overrides: the same in both layouts, since they name Switch buttons.
  struct Override {
    const char* name;
    std::string value;
    int bit;  // XInput bit index; -1 / -2 = left / right trigger
  };
#define REX_INPUT_OVERRIDES(P)                                                                      \
  {                                                                                                 \
    {"input_" #P "_a", REXCVAR_GET(input_##P##_a), BitIndex(X_INPUT_GAMEPAD_A)},                  \
    {"input_" #P "_b", REXCVAR_GET(input_##P##_b), BitIndex(X_INPUT_GAMEPAD_B)},                  \
    {"input_" #P "_x", REXCVAR_GET(input_##P##_x), BitIndex(X_INPUT_GAMEPAD_X)},                  \
    {"input_" #P "_y", REXCVAR_GET(input_##P##_y), BitIndex(X_INPUT_GAMEPAD_Y)},                  \
    {"input_" #P "_lb", REXCVAR_GET(input_##P##_lb), BitIndex(X_INPUT_GAMEPAD_LEFT_SHOULDER)},    \
    {"input_" #P "_rb", REXCVAR_GET(input_##P##_rb), BitIndex(X_INPUT_GAMEPAD_RIGHT_SHOULDER)},   \
    {"input_" #P "_lt", REXCVAR_GET(input_##P##_lt), -1},                                         \
    {"input_" #P "_rt", REXCVAR_GET(input_##P##_rt), -2},                                         \
    {"input_" #P "_start", REXCVAR_GET(input_##P##_start), BitIndex(X_INPUT_GAMEPAD_START)},      \
    {"input_" #P "_back", REXCVAR_GET(input_##P##_back), BitIndex(X_INPUT_GAMEPAD_BACK)},         \
    {"input_" #P "_ls", REXCVAR_GET(input_##P##_ls), BitIndex(X_INPUT_GAMEPAD_LEFT_THUMB)},       \
    {"input_" #P "_rs", REXCVAR_GET(input_##P##_rs), BitIndex(X_INPUT_GAMEPAD_RIGHT_THUMB)},      \
    {"input_" #P "_up", REXCVAR_GET(input_##P##_up), BitIndex(X_INPUT_GAMEPAD_DPAD_UP)},          \
    {"input_" #P "_down", REXCVAR_GET(input_##P##_down), BitIndex(X_INPUT_GAMEPAD_DPAD_DOWN)},    \
    {"input_" #P "_left", REXCVAR_GET(input_##P##_left), BitIndex(X_INPUT_GAMEPAD_DPAD_LEFT)},    \
    {"input_" #P "_right", REXCVAR_GET(input_##P##_right), BitIndex(X_INPUT_GAMEPAD_DPAD_RIGHT)}, \
  }
  const Override overrides[4][16] = {REX_INPUT_OVERRIDES(p1), REX_INPUT_OVERRIDES(p2), REX_INPUT_OVERRIDES(p3),
                                     REX_INPUT_OVERRIDES(p4)};
#undef REX_INPUT_OVERRIDES
  for (size_t player = 0; player < tables.size(); ++player) {
    for (const Override& o : overrides[player]) {
      if (o.value.empty()) continue;
      uint64_t mask = 0;
      if (!ParseButtonList(o.name, o.value, mask)) continue;
      for (ButtonTable& t : tables[player]) {
        if (o.bit == -1) t.left_trigger = mask;
        else if (o.bit == -2) t.right_trigger = mask;
        else t.buttons[o.bit] = mask;
      }
      REXLOG_INFO("{} = {}", o.name, o.value);
    }
  }
  std::lock_guard<std::mutex> lock(g_tables_mutex);
  g_tables = tables;
}

// blur-nx (2026-11-18): the game menu's buttons (input_menu_combo; SetGameMenuCombo): 0 until Setup sets them.
std::atomic<uint64_t> g_game_menu_combo{0};

// "A+B+X+Y+L+R" -> their buttons; 0 when a name is unknown or there are fewer than two.
uint64_t ParseMenuCombo(const std::string& text) {
  uint64_t mask = 0;
  std::string token;
  int count = 0;
  bool bad = false;
  auto flush = [&]() {
    if (token.empty()) return;
    uint64_t m = 0;
    if (!SwitchButtonByName(token, m) || m == 0) bad = true;
    mask |= m;
    ++count;
    token.clear();
  };
  for (char c : text) {
    if (c == '+' || c == ',' || c == ' ' || c == '\t')
      flush();
    else
      token += c;
  }
  flush();
  return bad || count < 2 || std::popcount(mask) < 2 ? 0 : mask;
}

// The presses of a single Joy-Con held sideways, as a two-handed controller reports the same places (the right face
// button is A, the bottom one B, the top one X, the left one Y). The system names a single Joy-Con's buttons as they
// are printed; held sideways the left Joy-Con's arrow buttons and the right Joy-Con's letters turn a quarter: same
// table as devkitPro's SDL (pad_mapping_left_joy / pad_mapping_right_joy). SL / SR are the triggers (ZL / ZR) and stay
// readable as SL / SR for input_p1_* ... input_p4_*; minus or plus is Start; the stick
// click is LSTICK.
uint64_t SidewaysLeftJoyCon(uint64_t p) {
  uint64_t v = 0;
  if (p & HidNpadButton_Down) v |= HidNpadButton_A;
  if (p & HidNpadButton_Left) v |= HidNpadButton_B;
  if (p & HidNpadButton_Right) v |= HidNpadButton_X;
  if (p & HidNpadButton_Up) v |= HidNpadButton_Y;
  if (p & HidNpadButton_LeftSL) v |= HidNpadButton_ZL | HidNpadButton_LeftSL;
  if (p & HidNpadButton_LeftSR) v |= HidNpadButton_ZR | HidNpadButton_LeftSR;
  if (p & HidNpadButton_Minus) v |= HidNpadButton_Plus;
  if (p & HidNpadButton_StickL) v |= HidNpadButton_StickL;
  return v;
}
uint64_t SidewaysRightJoyCon(uint64_t p) {
  uint64_t v = 0;
  if (p & HidNpadButton_X) v |= HidNpadButton_A;
  if (p & HidNpadButton_A) v |= HidNpadButton_B;
  if (p & HidNpadButton_Y) v |= HidNpadButton_X;
  if (p & HidNpadButton_B) v |= HidNpadButton_Y;
  if (p & HidNpadButton_RightSL) v |= HidNpadButton_ZL | HidNpadButton_RightSL;
  if (p & HidNpadButton_RightSR) v |= HidNpadButton_ZR | HidNpadButton_RightSR;
  if (p & HidNpadButton_Plus) v |= HidNpadButton_Plus;
  if (p & HidNpadButton_StickR) v |= HidNpadButton_StickL;
  return v;
}

// The order of this list is also the order in which events are sent if
// multiple buttons change at once. Same table as the SDL driver.
constexpr std::array<rex::ui::VirtualKey, 34> kVkLookup = {
    // 00 - True buttons from xinput button field
    rex::ui::VirtualKey::kXInputPadDpadUp,
    rex::ui::VirtualKey::kXInputPadDpadDown,
    rex::ui::VirtualKey::kXInputPadDpadLeft,
    rex::ui::VirtualKey::kXInputPadDpadRight,
    rex::ui::VirtualKey::kXInputPadStart,
    rex::ui::VirtualKey::kXInputPadBack,
    rex::ui::VirtualKey::kXInputPadLThumbPress,
    rex::ui::VirtualKey::kXInputPadRThumbPress,
    rex::ui::VirtualKey::kXInputPadLShoulder,
    rex::ui::VirtualKey::kXInputPadRShoulder,
    rex::ui::VirtualKey::kNone, /* Guide has no VK */
    rex::ui::VirtualKey::kNone, /* Unknown */
    rex::ui::VirtualKey::kXInputPadA,
    rex::ui::VirtualKey::kXInputPadB,
    rex::ui::VirtualKey::kXInputPadX,
    rex::ui::VirtualKey::kXInputPadY,
    // 16 - Fake buttons generated from analog inputs
    rex::ui::VirtualKey::kXInputPadLTrigger,
    rex::ui::VirtualKey::kXInputPadRTrigger,
    // 18
    rex::ui::VirtualKey::kXInputPadLThumbUp,
    rex::ui::VirtualKey::kXInputPadLThumbDown,
    rex::ui::VirtualKey::kXInputPadLThumbRight,
    rex::ui::VirtualKey::kXInputPadLThumbLeft,
    rex::ui::VirtualKey::kXInputPadLThumbUpLeft,
    rex::ui::VirtualKey::kXInputPadLThumbUpRight,
    rex::ui::VirtualKey::kXInputPadLThumbDownRight,
    rex::ui::VirtualKey::kXInputPadLThumbDownLeft,
    // 26
    rex::ui::VirtualKey::kXInputPadRThumbUp,
    rex::ui::VirtualKey::kXInputPadRThumbDown,
    rex::ui::VirtualKey::kXInputPadRThumbRight,
    rex::ui::VirtualKey::kXInputPadRThumbLeft,
    rex::ui::VirtualKey::kXInputPadRThumbUpLeft,
    rex::ui::VirtualKey::kXInputPadRThumbUpRight,
    rex::ui::VirtualKey::kXInputPadRThumbDownRight,
    rex::ui::VirtualKey::kXInputPadRThumbDownLeft,
};

enum class RepeatState {
  kIdle,       // no buttons pressed or repeating has ended
  kWaiting,    // a button is held and the delay is awaited
  kRepeating,  // actively repeating at a rate
};

int16_t ClampStickAxis(s32 value) {
  return static_cast<int16_t>(std::clamp<s32>(value, INT16_MIN, INT16_MAX));
}

// nfsmw-nx (its SDK, rebase 2026-12-02): the input_left_stick_* response.
struct StickResponse {
  double deadzone;
  double anti_deadzone;
  double outer_deadzone;
  double curve;
};

StickResponse LeftStickResponse() {
  return {REXCVAR_GET(input_left_stick_deadzone), REXCVAR_GET(input_left_stick_anti_deadzone),
          REXCVAR_GET(input_left_stick_outer_deadzone), REXCVAR_GET(input_left_stick_curve)};
}

bool IsIdentity(const StickResponse& r) {
  return r.deadzone <= 0.0 && r.anti_deadzone <= 0.0 && r.outer_deadzone <= 0.0 && r.curve == 1.0;
}

// One axis through the left stick response: dead zone, then the travel stretched from the anti dead zone to full,
// shaped by the curve.
int16_t ShapeStickAxis(int16_t value, const StickResponse& r) {
  const double magnitude = std::abs(static_cast<double>(value)) / 32767.0;
  if (magnitude <= r.deadzone) {
    return 0;
  }
  const double span = std::max(1.0 - r.deadzone - r.outer_deadzone, 0.01);
  const double travel = std::pow(std::min((magnitude - r.deadzone) / span, 1.0), r.curve);
  const double output = std::min(r.anti_deadzone + (1.0 - r.anti_deadzone) * travel, 1.0);
  const auto shaped = static_cast<int16_t>(std::lround(output * 32767.0));
  return value < 0 ? static_cast<int16_t>(-shaped) : shaped;
}

// Check if the analog inputs exceed their thresholds to become a button press
// and build the bitfield.
uint64_t AnalogToKeyfield(const X_INPUT_GAMEPAD& gamepad) {
  uint64_t f = 0;

  f |= static_cast<uint64_t>(gamepad.left_trigger > kTriggerThreshold) << 16;
  f |= static_cast<uint64_t>(gamepad.right_trigger > kTriggerThreshold) << 17;

  auto thumb_x = static_cast<int16_t>(gamepad.thumb_lx);
  auto thumb_y = static_cast<int16_t>(gamepad.thumb_ly);
  for (size_t i = 0; i <= 8; i = i + 8) {
    uint64_t u = thumb_y > kThumbThreshold;
    uint64_t d = thumb_y < ~kThumbThreshold;
    uint64_t r = thumb_x > kThumbThreshold;
    uint64_t l = thumb_x < ~kThumbThreshold;
    if (u && l) {
      u = l = 0;
      f |= uint64_t(1) << (22 + i);
    }
    if (u && r) {
      u = r = 0;
      f |= uint64_t(1) << (23 + i);
    }
    if (d && r) {
      d = r = 0;
      f |= uint64_t(1) << (24 + i);
    }
    if (d && l) {
      d = l = 0;
      f |= uint64_t(1) << (25 + i);
    }
    f |= u << (18 + i);
    f |= d << (19 + i);
    f |= r << (20 + i);
    f |= l << (21 + i);

    thumb_x = static_cast<int16_t>(gamepad.thumb_rx);
    thumb_y = static_cast<int16_t>(gamepad.thumb_ry);
  }
  return f;
}

}  // namespace

struct SwitchInputDriver::Slot {
  HidNpadIdType npad_id = HidNpadIdType_No1;
  PadState pad{};
  bool own_player = false;  // the pad above is set up for input_console_own_player
  bool connected = false;
  DeviceId id = DeviceId::kInvalid;

  X_INPUT_STATE state{};
  bool state_changed = false;
  bool is_active = true;

  /*
   * One bit per menu shortcut, so it fires only on press and not while held.
   * See DispatchMenuShortcuts.
   */
  uint64_t menu_shortcuts = 0;
  // The game menu combo's shoulders: those the game got before the pair was held, and those kept from it.
  uint64_t combo_given = 0, combo_hidden = 0;

  // Keystroke synthesis, per pad rather than per guest user.
  uint64_t key_buttons = 0;
  RepeatState repeat_state = RepeatState::kIdle;
  uint8_t repeat_index = 0;
  uint32_t repeat_time = 0;

  // Vibration devices are initialized for one controller layout; redone only
  // when the attached layout changes.
  HidNpadIdType vibration_npad_id = HidNpadIdType_No1;
  uint32_t vibration_style = 0;
  int vibration_count = 0;
  std::array<HidVibrationDeviceHandle, 2> vibration_handles{};
  // The last value sent to the controller. Stack sampling put 5.8 % of the thread that prepares
  // each frame inside SetState: the game calls XInputSetState very often, and every call ended
  // in hidSendVibrationValues, an IPC request that blocks the thread. With vibration off
  // (input_vibracion = false) it kept sending "zero" over and over. If the requested value is
  // the same as the controller already has, nothing is sent: the controller is already in that
  // state.
  bool vibration_sent = false;
  uint16_t vibration_left = 0;
  uint16_t vibration_right = 0;
};

SwitchInputDriver::SwitchInputDriver(rex::ui::Window* window, size_t window_z_order)
    : InputDriver(window, window_z_order) {}

SwitchInputDriver::~SwitchInputDriver() {
  if (!initialized_) {
    return;
  }
  // XInput vibration holds until changed, so a pad left rumbling would keep
  // rumbling after the process exits.
  std::lock_guard<std::mutex> lock(mutex_);
  for (auto& slot : slots_) {
    if (slot && slot->vibration_count) {
      std::array<HidVibrationValue, 2> stop{};
      for (auto& value : stop) {
        value.freq_low = 160.0f;
        value.freq_high = 320.0f;
      }
      hidSendVibrationValues(slot->vibration_handles.data(), stop.data(), slot->vibration_count);
    }
  }
}

X_STATUS SwitchInputDriver::Setup() {
  // Reference counted in libnx. MarathonRecomp-NX found that without it the
  // first padUpdate can abort with 2345-0008 when HID was not brought up by
  // __appInit.
  Result rc = hidInitialize();
  if (R_FAILED(rc)) {
    REXLOG_ERROR("SwitchInputDriver: hidInitialize failed: 0x{:08X}", rc);
    return X_STATUS_UNSUCCESSFUL;
  }
  padConfigureInput(kSlotCount, HidNpadStyleSet_NpadStandard);

  static constexpr std::array<HidNpadIdType, kSlotCount> kNpadIds = {
      HidNpadIdType_No1, HidNpadIdType_No2, HidNpadIdType_No3, HidNpadIdType_No4};
  for (size_t i = 0; i < kSlotCount; ++i) {
    auto slot = std::make_unique<Slot>();
    slot->npad_id = kNpadIds[i];
    if (i == 0) {
      padInitialize(&slot->pad, HidNpadIdType_No1, HidNpadIdType_Handheld);
    } else {
      padInitialize(&slot->pad, kNpadIds[i]);
    }
    slots_[i] = std::move(slot);
  }
  hidPermitVibration(true);
  BuildButtonTables();
  if (!SetGameMenuCombo(REXCVAR_GET(input_menu_combo))) {
    REXLOG_WARN("input_menu_combo = \"{}\" is not two or more known buttons: L+R+RIGHT", REXCVAR_GET(input_menu_combo));
    SetGameMenuCombo("L+R+RIGHT");
  }
  initialized_ = true;
  return X_STATUS_SUCCESS;
}

namespace {
constexpr HidNpadIdType kPlayerNpads[] = {HidNpadIdType_No1, HidNpadIdType_No2, HidNpadIdType_No3, HidNpadIdType_No4};

// input_console_own_player, while the console's own buttons are there (handheld mode): they are player 1 and every connected
// controller moves one player up.
bool ConsoleOwnPlayer() {
  return REXCVAR_GET(input_console_own_player) &&
         (hidGetNpadStyleSet(HidNpadIdType_Handheld) & HidNpadStyleTag_NpadHandheld) != 0;
}
}  // namespace

void SwitchInputDriver::Poll(size_t index) {
  Slot& slot = *slots_[index];
  if (const bool own = ConsoleOwnPlayer(); own != slot.own_player) {
    slot.own_player = own;
    slot.npad_id = kPlayerNpads[own && index > 0 ? index - 1 : index];
    if (index > 0) {
      padInitialize(&slot.pad, slot.npad_id);
    } else if (own) {
      padInitialize(&slot.pad, HidNpadIdType_Handheld);
    } else {
      padInitialize(&slot.pad, HidNpadIdType_No1, HidNpadIdType_Handheld);
    }
    slot.vibration_count = 0;  // the motors are another controller's
    REXLOG_INFO("[input] player {}: {}", index + 1,
                own ? (index ? "the controller the system numbers " + std::to_string(index) : std::string("the console's own buttons"))
                    : (index ? "controller " + std::to_string(index + 1) : std::string("the console's own buttons and controller 1")));
  }
  padUpdate(&slot.pad);

  const bool connected = padIsConnected(&slot.pad);
  if (connected != slot.connected) {
    slot.connected = connected;
    REXLOG_INFO("[input] player {}: {}", index + 1, connected ? "connected" : "nothing connected any more");
    if (connected) {
      slot.id = DeviceId((uint64_t(++connection_counter_) << 32) | (kDeviceIdTag << 8) | index);
      slot.state = {};
      slot.state_changed = true;
      slot.key_buttons = 0;
      slot.repeat_state = RepeatState::kIdle;
      slot.vibration_count = 0;
    } else {
      slot.id = DeviceId::kInvalid;
    }
  }
  if (!connected) {
    return;
  }

  uint64_t held = padGetButtons(&slot.pad);
  HidAnalogStickState left = padGetStickPos(&slot.pad, 0);
  HidAnalogStickState right = padGetStickPos(&slot.pad, 1);
  // A single Joy-Con held sideways (input_joycon_sideways): its presses as a two-handed controller's, and its one stick
  // as the left stick, turned a quarter for the grip. The system is told the hold type when the setting changes.
  {
    static std::atomic<int> told{0};  // the system's default: held upright
    const int want = REXCVAR_GET(input_joycon_sideways) ? 1 : 0;
    int was = told.load(std::memory_order_relaxed);
    if (was != want && told.compare_exchange_strong(was, want)) {
      hidSetNpadJoyHoldType(want ? HidNpadJoyHoldType_Horizontal : HidNpadJoyHoldType_Vertical);
    }
  }
  if (index != 0 && REXCVAR_GET(input_joycon_sideways)) {
    const uint32_t style = padGetStyleSet(&slot.pad);
    const uint32_t whole = HidNpadStyleTag_NpadJoyDual | HidNpadStyleTag_NpadFullKey | HidNpadStyleTag_NpadHandheld;
    if (!(style & whole) && (style & HidNpadStyleTag_NpadJoyLeft)) {
      held = SidewaysLeftJoyCon(held);
      left = HidAnalogStickState{-left.y, left.x};
      right = HidAnalogStickState{};
    } else if (!(style & whole) && (style & HidNpadStyleTag_NpadJoyRight)) {
      held = SidewaysRightJoyCon(held);
      left = HidAnalogStickState{right.y, -right.x};
      right = HidAnalogStickState{};
    }
  }
  DispatchMenuShortcuts(slot, held);
  // The game menu's buttons (input_menu_combo). While all of them are held, none reaches the game. While its shoulders and
  // triggers (two or more of its L, R, ZL, ZR) are all held, its other buttons do not either, nor does the shoulder that
  // completed the pair, until it is let go (one held before it keeps reaching the game).
  {
    constexpr uint64_t kHeldFirst = HidNpadButton_L | HidNpadButton_R | HidNpadButton_ZL | HidNpadButton_ZR;
    const uint64_t combo = g_game_menu_combo.load(std::memory_order_relaxed);
    if (combo != 0 && (held & combo) == combo) {
      held &= ~combo;
    }
    const uint64_t first = combo & kHeldFirst;
    const bool pair = std::popcount(first) >= 2 && (held & first) == first;
    if (pair) {
      held &= ~(combo & ~first);
    }
    slot.combo_hidden &= held;
    if (pair) {
      slot.combo_hidden |= first & ~slot.combo_given;
    }
    held &= ~slot.combo_hidden;
    slot.combo_given = held & first;
  }
  X_INPUT_GAMEPAD gamepad{};
  ButtonTable table;  // a copy: the game menu may rebuild the maps meanwhile
  {
    std::lock_guard<std::mutex> lock(g_tables_mutex);
    table = g_tables[index < g_tables.size() ? index : 0][REXCVAR_GET(input_xbox_layout) ? 1 : 0];
  }
  uint16_t buttons = 0;
  for (int i = 0; i < 16; ++i) {
    if (held & table.buttons[i]) {
      buttons |= uint16_t(1u << i);
    }
  }
  gamepad.buttons = buttons;
  // ZL and ZR are digital.
  gamepad.left_trigger = (held & table.left_trigger) ? 0xFF : 0;
  gamepad.right_trigger = (held & table.right_trigger) ? 0xFF : 0;
  // HID reports up as positive Y, like XInput, so no inversion is needed.
  int16_t left_x = ClampStickAxis(left.x);
  int16_t left_y = ClampStickAxis(left.y);
  if (const StickResponse response = LeftStickResponse(); !IsIdentity(response)) {
    left_x = ShapeStickAxis(left_x, response);
    left_y = ShapeStickAxis(left_y, response);
  }
  gamepad.thumb_lx = left_x;
  gamepad.thumb_ly = left_y;
  gamepad.thumb_rx = ClampStickAxis(right.x);
  gamepad.thumb_ry = ClampStickAxis(right.y);
  if (REXCVAR_GET(input_right_stick_throttle)) {  // rex/input/right_stick_throttle_rule.h
    gamepad.right_trigger = ::rex::input::ThrottleTrigger(gamepad.right_trigger, right.x);
    gamepad.thumb_rx = static_cast<int16_t>(0);
    gamepad.thumb_ry = static_cast<int16_t>(0);
  }
  /*
   * With the debug overlay open, L+R and the right stick move it (debug_overlay.cpp,
   * on the UI thread). While L and R are held, the game sees neither those two
   * buttons nor the right stick.
   */
  constexpr uint64_t kMoverOverlay = HidNpadButton_L | HidNpadButton_R;
  if ((held & kMoverOverlay) == kMoverOverlay && rex::ui::DebugOverlayAbierto()) {
    // The XInput state fields are stored big-endian: they are rewritten whole.
    gamepad.buttons = static_cast<uint16_t>(
        buttons & ~(X_INPUT_GAMEPAD_LEFT_SHOULDER | X_INPUT_GAMEPAD_RIGHT_SHOULDER));
    gamepad.thumb_rx = static_cast<int16_t>(0);
    gamepad.thumb_ry = static_cast<int16_t>(0);
  }

  if (std::memcmp(&gamepad, &slot.state.gamepad, sizeof(gamepad)) != 0) {
    slot.state.gamepad = gamepad;
    slot.state_changed = true;
  }
}


/* From the profiler (switch_perf.cpp): turns the GPU A/B test lap on and off. */
extern "C" void RexSwitchPerfToggleAb(void);
/*
 * The SDK menus, on the controller
 *
 * On the PC they are function keys (see RegisterBind in rex_app.cpp): F3 debug,
 * F4 settings, F7 achievements and the tilde key for the log console. The Switch
 * has no keyboard, so they go to combinations with L+R, which no game uses
 * together with the D-pad:
 *
 *   L + R + Up    -> debug overlay (counters, statistics)
 *   L + R + Right -> the game menu (input_menu_combo; it has the settings and the achievements)
 *   L + R + Down  -> the new version's card (rex_switch_update_combo, the app's)
 *   L + R + ZL    -> GPU A/B test lap (for measuring, not for playing)
 *   L + R + right stick -> moves the debug overlay if it is open
 *                          (its position is saved; see Poll and debug_overlay.cpp)
 *
 * It fires once per press, not while held: each shortcut stores its bit in
 * slot.menu_shortcuts with the state from the previous poll.
 */
void SwitchInputDriver::DispatchMenuShortcuts(Slot& slot, uint64_t held) {
  struct Atajo {
    uint64_t boton;
    rex::ui::VirtualKey tecla;
  };
  constexpr uint64_t kModificador = HidNpadButton_L | HidNpadButton_R;
  static const Atajo kAtajos[] = {
      {HidNpadButton_Up, rex::ui::VirtualKey::kF3},
  };

  // A shortcut whose buttons are all in input_menu_combo is the game menu's alone.
  const uint64_t combo_menu = g_game_menu_combo.load(std::memory_order_relaxed);
  const auto del_menu = [combo_menu](uint64_t botones) { return combo_menu != 0 && (botones & ~combo_menu) == 0; };
  const bool modificador = (held & kModificador) == kModificador;
  for (size_t i = 0; i < std::size(kAtajos); ++i) {
    const uint64_t bit = uint64_t(1) << i;
    const bool ahora =
        modificador && (held & kAtajos[i].boton) != 0 && !del_menu(kModificador | kAtajos[i].boton);
    const bool antes = (slot.menu_shortcuts & bit) != 0;
    if (ahora && !antes) {
      /*
       * Each shortcut creates or destroys an ImGui menu, and the UI thread
       * draws them continuously while any is open. From this game thread a
       * menu could be deleted in the middle of its Draw, so it is done on the
       * UI thread.
       */
      const rex::ui::VirtualKey vk = kAtajos[i].tecla;
      auto pulsar = [vk] {
        rex::ui::KeyEvent tecla(nullptr, vk, 1, false, false, false, false, false);
        rex::ui::ProcessKeyEvent(tecla);
      };
      rex::ui::Window* const ventana = ventana_ui_.load(std::memory_order_acquire);
      if (!ventana || !ventana->app_context().CallInUIThread(pulsar)) {
        pulsar();
      }
      REXLOG_INFO("atajo de menu: {}", rex::ui::VirtualKeyToString(vk));
    }
    slot.menu_shortcuts = ahora ? (slot.menu_shortcuts | bit) : (slot.menu_shortcuts & ~bit);
  }

  /*
   * L+R+ZL starts the A/B test lap (switch_perf.cpp). It sends no key to the
   * game: it talks directly to the profiler. It is kept apart from the loop
   * above because that one translates buttons into keys and this is not a key.
   */
  const uint64_t kBitAb = uint64_t(1) << 8;
  const bool ab_ahora = modificador && (held & HidNpadButton_ZL) != 0;
  const bool ab_antes = (slot.menu_shortcuts & kBitAb) != 0;
  if (ab_ahora && !ab_antes) {
    RexSwitchPerfToggleAb();
    REXLOG_INFO("atajo de menu: pruebas A/B de GPU");
  }
  slot.menu_shortcuts = ab_ahora ? (slot.menu_shortcuts | kBitAb)
                                 : (slot.menu_shortcuts & ~kBitAb);

  // L + R + Down: the app's (the new version's card).
  if (rex_switch_update_combo) {
    const uint64_t kBitUpdate = uint64_t(1) << 22;
    const bool now = modificador && (held & HidNpadButton_Down) != 0 && !del_menu(kModificador | HidNpadButton_Down);
    const bool before = (slot.menu_shortcuts & kBitUpdate) != 0;
    if (now && !before && !rex::ui::GameInputBlocked()) {
      rex_switch_update_combo();
    }
    slot.menu_shortcuts = now ? (slot.menu_shortcuts | kBitUpdate) : (slot.menu_shortcuts & ~kBitUpdate);
  }

  // The game menu (blur-nx, 2026-11-18): the application's F8 bind, on the UI thread as the menus above. The menu closes
  // itself on + and owns every button meanwhile (rex::ui::GameInputBlocked). One dispatch per 500 ms across all slots: the
  // same press seen on two pads opened and closed it.
  const uint64_t kBitGameMenu = uint64_t(1) << 10;
  const bool game_menu_now = combo_menu != 0 && (held & combo_menu) == combo_menu;
  const bool game_menu_before = (slot.menu_shortcuts & kBitGameMenu) != 0;
  static std::atomic<int64_t> game_menu_last_ms{INT64_MIN / 2};
  const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count();
  int64_t last_ms = game_menu_last_ms.load(std::memory_order_relaxed);
  if (game_menu_now && !game_menu_before && now_ms - last_ms >= 500 &&
      game_menu_last_ms.compare_exchange_strong(last_ms, now_ms, std::memory_order_relaxed)) {
    auto press = [] {
      rex::ui::KeyEvent keystroke(nullptr, rex::ui::VirtualKey::kF8, 1, false, false, false, false, false);
      rex::ui::ProcessKeyEvent(keystroke);
    };
    rex::ui::Window* const window = ventana_ui_.load(std::memory_order_acquire);
    if (!window || !window->app_context().CallInUIThread(press)) {
      press();
    }
    REXLOG_INFO("menu shortcut: the game menu (input_menu_combo)");
  }
  slot.menu_shortcuts = game_menu_now ? (slot.menu_shortcuts | kBitGameMenu) : (slot.menu_shortcuts & ~kBitGameMenu);
}

SwitchInputDriver::Slot* SwitchInputDriver::FindSlot(DeviceId id) {
  const size_t index = static_cast<uint64_t>(id) & 0xFF;
  if (id == DeviceId::kInvalid || index >= kSlotCount) {
    return nullptr;
  }
  Poll(index);
  Slot* slot = slots_[index].get();
  return slot->connected && slot->id == id ? slot : nullptr;
}

void SwitchInputDriver::EnumerateDevices(std::vector<DeviceInfo>& out) {
  if (!initialized_) {
    return;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  for (size_t i = 0; i < kSlotCount; ++i) {
    Poll(i);
    const Slot& slot = *slots_[i];
    if (!slot.connected) {
      continue;
    }
    DeviceInfo info;
    info.id = slot.id;
    const uint32_t style = padGetStyleSet(&slot.pad);
    if (i == 0 && slot.pad.active_handheld) {
      info.name = "Nintendo Switch (handheld)";
    } else if (style & HidNpadStyleTag_NpadFullKey) {
      info.name = "Pro Controller";
    } else if (style & HidNpadStyleTag_NpadJoyDual) {
      info.name = "Joy-Con (L/R)";
    } else if (style & HidNpadStyleTag_NpadJoyLeft) {
      info.name = "Joy-Con (L)";
    } else if (style & HidNpadStyleTag_NpadJoyRight) {
      info.name = "Joy-Con (R)";
    } else {
      info.name = "Nintendo Switch controller";
    }
    info.guid = "switch-npad-" + std::to_string(i + 1);
    info.synthetic = false;
    out.push_back(std::move(info));
  }
}

X_RESULT SwitchInputDriver::GetDeviceState(DeviceId id, X_INPUT_STATE* out_state) {
  std::lock_guard<std::mutex> lock(mutex_);
  Slot* slot = FindSlot(id);
  if (!slot) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }

  // Make sure packet_number is only incremented by 1, even if there have been
  // multiple updates between GetState calls. Also track `is_active` to
  // increment the packet number if it changed.
  const bool is_active = this->is_active();
  if (is_active != slot->is_active || (is_active && slot->state_changed)) {
    slot->state.packet_number = uint32_t(slot->state.packet_number) + 1;
    slot->is_active = is_active;
    slot->state_changed = false;
  }
  std::memcpy(out_state, &slot->state, sizeof(*out_state));
  if (!is_active) {
    // Simulate an "untouched" controller.
    std::memset(&out_state->gamepad, 0, sizeof(out_state->gamepad));
  }
  return X_ERROR_SUCCESS;
}

X_RESULT SwitchInputDriver::GetDeviceCapabilities(DeviceId id, uint32_t flags,
                                                  X_INPUT_CAPABILITIES* out_caps) {
  (void)flags;
  if (!out_caps) {
    return X_ERROR_BAD_ARGUMENTS;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  Slot* slot = FindSlot(id);
  if (!slot) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }
  std::memset(out_caps, 0, sizeof(*out_caps));
  out_caps->type = 0x01;      // XINPUT_DEVTYPE_GAMEPAD
  out_caps->sub_type = 0x01;  // XINPUT_DEVSUBTYPE_GAMEPAD
  const bool handheld = slot->npad_id == HidNpadIdType_No1 && slot->pad.active_handheld;
  out_caps->flags = handheld ? 0 : X_INPUT_CAPS_WIRELESS;
  out_caps->gamepad.buttons = 0xF3FF;
  out_caps->gamepad.left_trigger = 0xFF;
  out_caps->gamepad.right_trigger = 0xFF;
  out_caps->gamepad.thumb_lx = static_cast<int16_t>(0xFFFFu);
  out_caps->gamepad.thumb_ly = static_cast<int16_t>(0xFFFFu);
  out_caps->gamepad.thumb_rx = static_cast<int16_t>(0xFFFFu);
  out_caps->gamepad.thumb_ry = static_cast<int16_t>(0xFFFFu);
  out_caps->vibration.left_motor_speed = 0xFFFFu;
  out_caps->vibration.right_motor_speed = 0xFFFFu;
  return X_ERROR_SUCCESS;
}

X_RESULT SwitchInputDriver::SetDeviceVibration(DeviceId id, X_INPUT_VIBRATION* vibration) {
  std::lock_guard<std::mutex> lock(mutex_);
  Slot* slot = FindSlot(id);
  if (!slot) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }

  HidNpadIdType npad_id = slot->npad_id;
  uint32_t style = 0;
  int count = 0;
  if (slot->npad_id == HidNpadIdType_No1 && slot->pad.active_handheld) {
    npad_id = HidNpadIdType_Handheld;
    style = HidNpadStyleTag_NpadHandheld;
    count = 2;
  } else {
    const uint32_t attached = hidGetNpadStyleSet(npad_id);
    if (attached & HidNpadStyleTag_NpadFullKey) {
      style = HidNpadStyleTag_NpadFullKey;
      count = 2;
    } else if (attached & HidNpadStyleTag_NpadJoyDual) {
      style = HidNpadStyleTag_NpadJoyDual;
      count = 2;
    } else if (attached & HidNpadStyleTag_NpadJoyLeft) {
      style = HidNpadStyleTag_NpadJoyLeft;
      count = 1;
    } else if (attached & HidNpadStyleTag_NpadJoyRight) {
      style = HidNpadStyleTag_NpadJoyRight;
      count = 1;
    } else {
      // Nothing that can rumble.
      return X_ERROR_SUCCESS;
    }
  }

  if (!slot->vibration_count || slot->vibration_npad_id != npad_id ||
      slot->vibration_style != style) {
    Result rc = hidInitializeVibrationDevices(slot->vibration_handles.data(), count, npad_id,
                                              static_cast<HidNpadStyleTag>(style));
    if (R_FAILED(rc)) {
      slot->vibration_count = 0;
      return X_ERROR_FUNCTION_FAILED;
    }
    slot->vibration_npad_id = npad_id;
    slot->vibration_style = style;
    slot->vibration_count = count;
    slot->vibration_sent = false;  // new or reassigned controller: it needs the state sent
  }

  // See the vibration_sent comment in Slot: same value as the last one sent, nothing to do.
  const uint16_t izquierdo = uint16_t(vibration->left_motor_speed);
  const uint16_t derecho = uint16_t(vibration->right_motor_speed);
  if (slot->vibration_sent && slot->vibration_left == izquierdo &&
      slot->vibration_right == derecho) {
    return X_ERROR_SUCCESS;
  }

  // XInput's left motor is the heavy low-frequency one, the right motor the
  // light high-frequency one.
  HidVibrationValue value{};
  value.amp_low = float(uint16_t(vibration->left_motor_speed)) / 65535.0f;
  value.freq_low = 160.0f;
  value.amp_high = float(uint16_t(vibration->right_motor_speed)) / 65535.0f;
  value.freq_high = 320.0f;
  std::array<HidVibrationValue, 2> values = {value, value};
  if (R_FAILED(hidSendVibrationValues(slot->vibration_handles.data(), values.data(),
                                      slot->vibration_count))) {
    slot->vibration_sent = false;  // retried on the next call
    return X_ERROR_FUNCTION_FAILED;
  }
  slot->vibration_sent = true;
  slot->vibration_left = izquierdo;
  slot->vibration_right = derecho;
  return X_ERROR_SUCCESS;
}

X_RESULT SwitchInputDriver::GetDeviceKeystroke(DeviceId id, uint32_t flags,
                                               X_INPUT_KEYSTROKE* out_keystroke) {
  (void)flags;
  if (!out_keystroke) {
    return X_ERROR_BAD_ARGUMENTS;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  Slot* slot = FindSlot(id);
  if (!slot) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }

  // If input is not active (e.g. due to a dialog overlay), force buttons to
  // "unpressed". The algorithm will automatically send UP events when
  // 'is_active()' goes low and DOWN events when it goes high again.
  const bool is_active = this->is_active();
  const uint64_t curr_butts =
      is_active ? (static_cast<uint64_t>(static_cast<uint16_t>(slot->state.gamepad.buttons)) |
                   AnalogToKeyfield(slot->state.gamepad))
                : uint64_t(0);

  // Handle repeating
  const auto guest_now = static_cast<uint32_t>(rex::chrono::Clock::QueryGuestUptimeMillis());
  if (slot->repeat_state == RepeatState::kWaiting &&
      (slot->repeat_time + kRepeatDelayMs < guest_now)) {
    slot->repeat_state = RepeatState::kRepeating;
  }
  if (slot->repeat_state == RepeatState::kRepeating &&
      (slot->repeat_time + kRepeatRateMs < guest_now)) {
    slot->repeat_time = guest_now;
    rex::ui::VirtualKey vk = kVkLookup.at(slot->repeat_index);
    out_keystroke->virtual_key = uint16_t(vk);
    out_keystroke->unicode = 0;
    // InputSystem stamps the guest user this device is assigned to.
    out_keystroke->user_index = 0;
    out_keystroke->hid_code = 0;
    out_keystroke->flags = X_INPUT_KEYSTROKE_KEYDOWN | X_INPUT_KEYSTROKE_REPEAT;
    return X_ERROR_SUCCESS;
  }

  const uint64_t butts_changed = curr_butts ^ slot->key_buttons;
  if (!butts_changed) {
    return X_ERROR_EMPTY;
  }

  // First try to clear buttons with up events. This is to match xinput
  // behavior when transitioning thumb sticks, e.g. so that THUMB_UPLEFT is
  // up before THUMB_LEFT is down.
  for (auto [clear_pass, pass] = std::tuple{true, 0}; pass < 2; clear_pass = false, pass++) {
    for (uint8_t i = 0; i < uint8_t(std::size(kVkLookup)); i++) {
      const uint64_t fbutton = uint64_t(1) << i;
      if (!(butts_changed & fbutton)) {
        continue;
      }
      rex::ui::VirtualKey vk = kVkLookup.at(i);
      if (vk == rex::ui::VirtualKey::kNone) {
        continue;
      }

      out_keystroke->virtual_key = uint16_t(vk);
      out_keystroke->unicode = 0;
      out_keystroke->user_index = 0;
      out_keystroke->hid_code = 0;

      const bool is_pressed = curr_butts & fbutton;
      if (clear_pass && !is_pressed) {
        out_keystroke->flags = X_INPUT_KEYSTROKE_KEYUP;
        slot->key_buttons &= ~fbutton;
        slot->repeat_state = RepeatState::kIdle;
        return X_ERROR_SUCCESS;
      }
      if (!clear_pass && is_pressed) {
        out_keystroke->flags = X_INPUT_KEYSTROKE_KEYDOWN;
        slot->key_buttons |= fbutton;
        slot->repeat_state = RepeatState::kWaiting;
        slot->repeat_index = i;
        slot->repeat_time = guest_now;
        return X_ERROR_SUCCESS;
      }
    }
  }
  return X_ERROR_EMPTY;
}

// The button maps built again from input_p1_* ... input_p4_* (set them first).
void RebuildButtonMaps() { BuildButtonTables(); }

// The game menu's buttons from now on (input_menu_combo's form); false (nothing changed) when the text is not two or more
// known buttons.
bool SetGameMenuCombo(const std::string& text) {
  const uint64_t mask = ParseMenuCombo(text);
  if (mask == 0) {
    return false;
  }
  g_game_menu_combo.store(mask, std::memory_order_relaxed);
  REXLOG_INFO("game menu buttons: {}", text);
  return true;
}

}  // namespace rex::input::nx
