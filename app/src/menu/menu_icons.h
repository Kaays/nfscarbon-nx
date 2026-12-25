// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: the game menu's icons, drawn with lines (nothing of the game's is in them). Each fits a square of side
// 's' around its centre.
#pragma once

#include <imgui.h>

#include <cmath>
#include <cstring>
#include <string>

namespace blur {

enum class MenuIcon {
  kNone, kGear, kScreen, kTrophy, kPad, kGlobe, kGauge, kChip, kBolt, kHeadlight, kRumble, kLayout, kJoyCon, kThrottle,
  kStick, kKeys, kDrop, kLetter, kHalf, kMotion, kHandheld, kTv, kDynamic, kSmooth, kUpscale, kSharp, kTexture, kScene, kSun,
  kUp, kDown, kLeft, kRight, kBars, kReset, kText
};

// The icon of a row, by its key (MenuIcon::kNone: none).
inline MenuIcon IconOfKey(const std::string& key) {
  struct Pair {
    const char* key;
    MenuIcon icon;
  };
  static constexpr Pair kIcons[] = {
      {"menu_language", MenuIcon::kGlobe},
      {"carbon_gpu_fps_cap", MenuIcon::kGauge},
      {"four_core_mode", MenuIcon::kChip},
      {"nfscarbon_switch_gpu_mhz", MenuIcon::kBolt},
      {"nfscarbon_headlight_hold", MenuIcon::kHeadlight},
      {"input_vibracion", MenuIcon::kRumble},
      {"input_xbox_layout", MenuIcon::kLayout},
      {"input_joycon_sideways", MenuIcon::kJoyCon},
      {"input_console_own_player", MenuIcon::kLayout},
      {"input_right_stick_throttle", MenuIcon::kThrottle},
      {"#stick", MenuIcon::kStick},
      {"input_menu_combo", MenuIcon::kKeys},
      {"menu_color", MenuIcon::kDrop},
      {"menu_font", MenuIcon::kLetter},
      {"menu_background_opacity", MenuIcon::kHalf},
      {"banjo_renut_render_height_handheld", MenuIcon::kHandheld},
      {"banjo_renut_dynamic_resolution_handheld", MenuIcon::kDynamic},
      {"banjo_renut_render_height_docked", MenuIcon::kTv},
      {"banjo_renut_dynamic_resolution_docked", MenuIcon::kDynamic},
      {"renut_aa_handheld", MenuIcon::kSmooth},
      {"renut_aa_docked", MenuIcon::kSmooth},
      {"carbon_gpu_motion_blur", MenuIcon::kMotion},
      {"renut_lsfg_mode", MenuIcon::kGauge},
      {"renut_lsfg_performance", MenuIcon::kChip},
      {"banjo_renut_upscale_filter", MenuIcon::kUpscale},
      {"renut_mako_sharpness", MenuIcon::kSharp},
      {"renut_anisotropic_filtering", MenuIcon::kTexture},
      {"nfscarbon_lod_bias", MenuIcon::kScene},
      {"ssasr_brightness", MenuIcon::kSun},
      {"#reset", MenuIcon::kReset},
  };
  for (const Pair& p : kIcons)
    if (key == p.key)
      return p.icon;
  // The controls' rows: input_pN_<button>.
  if (key.rfind("input_p", 0) == 0 && key.size() > 9 && key[8] == '_') {
    const std::string b = key.substr(9);
    if (b == "up") return MenuIcon::kUp;
    if (b == "down") return MenuIcon::kDown;
    if (b == "left") return MenuIcon::kLeft;
    if (b == "right") return MenuIcon::kRight;
    if (b == "start" || b == "back") return MenuIcon::kBars;
    if (b == "ls" || b == "rs") return MenuIcon::kStick;
    return MenuIcon::kText;
  }
  return MenuIcon::kNone;
}

// text: for kText, the letters in the pill.
inline void DrawMenuIcon(ImDrawList* dl, MenuIcon icon, ImVec2 c, float s, ImU32 col, const char* text = nullptr) {
  const float r = s * 0.5f;
  const float w = std::max(1.25f, s * 0.085f);  // the lines' width
  const auto P = [&](float x, float y) { return ImVec2(c.x + x * r, c.y + y * r); };  // -1..1 to the square
  const auto line = [&](float x0, float y0, float x1, float y1) { dl->AddLine(P(x0, y0), P(x1, y1), col, w); };
  const auto rect = [&](float x0, float y0, float x1, float y1, float round) {
    dl->AddRect(P(x0, y0), P(x1, y1), col, round * r, 0, w);
  };
  const auto fill = [&](float x0, float y0, float x1, float y1, float round = 0.0f) {
    dl->AddRectFilled(P(x0, y0), P(x1, y1), col, round * r);
  };
  const auto ring = [&](float x, float y, float radius) { dl->AddCircle(P(x, y), radius * r, col, 0, w); };
  const auto dot = [&](float x, float y, float radius) { dl->AddCircleFilled(P(x, y), radius * r, col); };
  const auto arc = [&](float x, float y, float radius, float a0, float a1) {
    dl->PathArcTo(P(x, y), radius * r, a0, a1);
    dl->PathStroke(col, 0, w);
  };
  constexpr float kPi = 3.14159265f;
  switch (icon) {
    case MenuIcon::kNone:
      break;
    case MenuIcon::kGear:
      ring(0, 0, 0.58f);
      dot(0, 0, 0.2f);
      for (int i = 0; i < 8; ++i) {
        const float a = kPi * 0.25f * float(i);
        line(std::cos(a) * 0.62f, std::sin(a) * 0.62f, std::cos(a) * 0.95f, std::sin(a) * 0.95f);
      }
      break;
    case MenuIcon::kScreen:
    case MenuIcon::kTv:
      rect(-0.95f, -0.72f, 0.95f, 0.45f, 0.12f);
      line(0, 0.45f, 0, 0.78f);
      line(-0.45f, 0.8f, 0.45f, 0.8f);
      break;
    case MenuIcon::kTrophy:
      dl->PathLineTo(P(-0.5f, -0.85f));
      dl->PathLineTo(P(0.5f, -0.85f));
      dl->PathLineTo(P(0.45f, -0.15f));
      dl->PathLineTo(P(0, 0.2f));
      dl->PathLineTo(P(-0.45f, -0.15f));
      dl->PathStroke(col, ImDrawFlags_Closed, w);
      arc(-0.52f, -0.5f, 0.34f, kPi * 0.5f, kPi * 1.5f);
      arc(0.52f, -0.5f, 0.34f, -kPi * 0.5f, kPi * 0.5f);
      line(0, 0.2f, 0, 0.7f);
      line(-0.45f, 0.82f, 0.45f, 0.82f);
      break;
    case MenuIcon::kPad:
      rect(-0.98f, -0.52f, 0.98f, 0.52f, 0.5f);
      line(-0.7f, 0, -0.26f, 0);
      line(-0.48f, -0.22f, -0.48f, 0.22f);
      dot(0.34f, 0.12f, 0.13f);
      dot(0.64f, -0.12f, 0.13f);
      break;
    case MenuIcon::kGlobe:
      ring(0, 0, 0.88f);
      dl->AddEllipse(c, ImVec2(r * 0.4f, r * 0.88f), col, 0.0f, 0, w);
      line(-0.86f, 0, 0.86f, 0);
      break;
    case MenuIcon::kGauge:
      arc(0, 0.2f, 0.9f, kPi * 0.95f, kPi * 2.05f);
      line(0, 0.2f, 0.45f, -0.35f);
      dot(0, 0.2f, 0.16f);
      line(-0.5f, 0.68f, 0.5f, 0.68f);
      break;
    case MenuIcon::kChip:
      rect(-0.6f, -0.6f, 0.6f, 0.6f, 0.1f);
      for (const float x : {-0.24f, 0.24f})
        for (const float y : {-0.24f, 0.24f}) fill(x - 0.15f, y - 0.15f, x + 0.15f, y + 0.15f);
      for (const float t : {-0.3f, 0.3f}) {
        line(t, -0.95f, t, -0.62f), line(t, 0.62f, t, 0.95f);
        line(-0.95f, t, -0.62f, t), line(0.62f, t, 0.95f, t);
      }
      break;
    case MenuIcon::kBolt: {
      dl->AddTriangleFilled(P(0.22f, -0.95f), P(-0.55f, 0.15f), P(0.12f, 0.15f), col);
      dl->AddTriangleFilled(P(-0.22f, 0.95f), P(0.55f, -0.15f), P(-0.12f, -0.15f), col);
      break;
    }
    case MenuIcon::kHeadlight:
      arc(0.05f, 0, 0.7f, -kPi * 0.5f, kPi * 0.5f);
      line(0.05f, -0.72f, 0.05f, 0.72f);
      for (const float y : {-0.5f, 0.0f, 0.5f}) line(-0.92f, y + 0.12f, -0.2f, y);
      break;
    case MenuIcon::kRumble:
      rect(-0.38f, -0.8f, 0.38f, 0.8f, 0.2f);
      line(-0.68f, -0.4f, -0.68f, 0.4f), line(0.68f, -0.4f, 0.68f, 0.4f);
      line(-0.95f, -0.2f, -0.95f, 0.2f), line(0.95f, -0.2f, 0.95f, 0.2f);
      break;
    case MenuIcon::kLayout:
      ring(0, -0.6f, 0.28f), ring(0, 0.6f, 0.28f), ring(-0.6f, 0, 0.28f), dot(0.6f, 0, 0.32f);
      break;
    case MenuIcon::kJoyCon:
      rect(-0.98f, -0.42f, 0.98f, 0.42f, 0.4f);
      ring(-0.46f, 0, 0.2f);
      dot(0.3f, 0, 0.1f), dot(0.7f, 0, 0.1f), dot(0.5f, -0.2f, 0.1f), dot(0.5f, 0.2f, 0.1f);
      break;
    case MenuIcon::kThrottle:
      ring(-0.35f, 0, 0.52f);
      dot(-0.18f, 0, 0.2f);
      line(0.4f, -0.42f, 0.88f, 0), line(0.88f, 0, 0.4f, 0.42f);
      break;
    case MenuIcon::kStick:
      ring(0, 0, 0.85f);
      dot(0, 0, 0.42f);
      break;
    case MenuIcon::kKeys:
      rect(-0.92f, -0.6f, 0.0f, 0.3f, 0.15f);
      rect(0.1f, -0.3f, 0.95f, 0.6f, 0.15f);
      line(-0.46f, -0.4f, -0.46f, 0.1f), line(-0.7f, -0.15f, -0.22f, -0.15f);
      break;
    case MenuIcon::kDrop:
      dl->PathLineTo(P(0, -0.95f));
      dl->PathArcTo(P(0, 0.28f), r * 0.6f, -kPi * 0.12f, kPi * 1.12f);
      dl->PathStroke(col, ImDrawFlags_Closed, w);
      arc(0, 0.28f, 0.32f, kPi * 0.1f, kPi * 0.6f);
      break;
    case MenuIcon::kLetter:
      line(-0.62f, 0.8f, 0, -0.8f), line(0, -0.8f, 0.62f, 0.8f), line(-0.36f, 0.2f, 0.36f, 0.2f);
      break;
    case MenuIcon::kHalf:
      ring(0, 0, 0.82f);
      dl->PathArcTo(c, r * 0.82f, -kPi * 0.5f, kPi * 0.5f);
      dl->PathFillConvex(col);
      break;
    case MenuIcon::kMotion:
      ring(0.38f, 0, 0.5f);
      line(-0.95f, -0.42f, -0.02f, -0.42f), line(-0.72f, 0, -0.3f, 0), line(-0.95f, 0.42f, -0.02f, 0.42f);
      break;
    case MenuIcon::kHandheld:
      rect(-0.98f, -0.55f, 0.98f, 0.55f, 0.2f);
      line(-0.55f, -0.55f, -0.55f, 0.55f), line(0.55f, -0.55f, 0.55f, 0.55f);
      dot(-0.77f, -0.15f, 0.1f), dot(0.77f, 0.15f, 0.1f);
      break;
    case MenuIcon::kDynamic:
      line(-0.4f, 0.8f, -0.4f, -0.75f), line(-0.75f, -0.4f, -0.4f, -0.78f), line(-0.4f, -0.78f, -0.05f, -0.4f);
      line(0.4f, -0.8f, 0.4f, 0.75f), line(0.05f, 0.4f, 0.4f, 0.78f), line(0.4f, 0.78f, 0.75f, 0.4f);
      break;
    case MenuIcon::kSmooth:
      for (int i = 0; i < 3; ++i) {
        const float x = -0.9f + 0.45f * float(i), y = 0.8f - 0.45f * float(i);
        line(x, y, x, y - 0.45f), line(x, y - 0.45f, x + 0.45f, y - 0.45f);
      }
      line(-0.45f, 0.85f, 0.9f, -0.5f);
      break;
    case MenuIcon::kUpscale:
      fill(-0.88f, 0.12f, -0.12f, 0.88f, 0.08f);
      rect(-0.88f, -0.88f, 0.88f, 0.88f, 0.1f);
      line(0.05f, -0.05f, 0.55f, -0.55f), line(0.2f, -0.55f, 0.56f, -0.55f), line(0.55f, -0.55f, 0.55f, -0.2f);
      break;
    case MenuIcon::kSharp:
      dl->AddTriangle(P(0, -0.85f), P(0.9f, 0.75f), P(-0.9f, 0.75f), col, w);
      line(0, -0.85f, 0, 0.75f);
      break;
    case MenuIcon::kTexture:
      dl->AddQuad(P(-0.4f, -0.7f), P(0.4f, -0.7f), P(0.95f, 0.75f), P(-0.95f, 0.75f), col, w);
      line(0, -0.7f, 0, 0.75f), line(-0.58f, -0.22f, 0.58f, -0.22f), line(-0.75f, 0.24f, 0.75f, 0.24f);
      break;
    case MenuIcon::kScene:
      line(-0.95f, 0.7f, -0.3f, -0.35f), line(-0.3f, -0.35f, 0.12f, 0.32f);
      line(-0.08f, 0.0f, 0.3f, -0.55f), line(0.3f, -0.55f, 0.95f, 0.7f), line(-0.95f, 0.7f, 0.95f, 0.7f);
      dot(-0.62f, -0.62f, 0.16f);
      break;
    case MenuIcon::kSun:
      ring(0, 0, 0.42f);
      for (int i = 0; i < 8; ++i) {
        const float a = kPi * 0.25f * float(i);
        line(std::cos(a) * 0.66f, std::sin(a) * 0.66f, std::cos(a) * 0.95f, std::sin(a) * 0.95f);
      }
      break;
    case MenuIcon::kUp:
    case MenuIcon::kDown:
    case MenuIcon::kLeft:
    case MenuIcon::kRight: {
      // A cross with the pressed arm filled.
      const float a = 0.3f, b = 0.92f;
      for (const ImVec2 p : {P(-a, -b), P(a, -b), P(a, -a), P(b, -a), P(b, a), P(a, a), P(a, b), P(-a, b), P(-a, a),
                             P(-b, a), P(-b, -a), P(-a, -a)})
        dl->PathLineTo(p);
      dl->PathStroke(col, ImDrawFlags_Closed, w);
      if (icon == MenuIcon::kUp) fill(-a, -b, a, -a);
      if (icon == MenuIcon::kDown) fill(-a, a, a, b);
      if (icon == MenuIcon::kLeft) fill(-b, -a, -a, a);
      if (icon == MenuIcon::kRight) fill(a, -a, b, a);
      break;
    }
    case MenuIcon::kBars:
      ring(0, 0, 0.88f);
      for (const float y : {-0.28f, 0.0f, 0.28f}) line(-0.4f, y, 0.4f, y);
      break;
    case MenuIcon::kReset:
      arc(0, 0, 0.72f, -kPi * 0.3f, kPi * 1.35f);
      line(-0.5f, -0.5f, -0.5f, -0.98f), line(-0.5f, -0.5f, -0.98f, -0.45f);
      break;
    case MenuIcon::kText:
      if (text && *text) {
        const bool one = std::strlen(text) == 1;
        if (one)
          ring(0, 0, 0.95f);
        else
          rect(-1.1f, -0.75f, 1.1f, 0.75f, 0.35f);
        ImFont* font = ImGui::GetFont();
        const float px = s * (one ? 0.78f : 0.62f);
        const ImVec2 t = font->CalcTextSizeA(px, 1e9f, 0.0f, text);
        dl->AddText(font, px, ImVec2(c.x - t.x * 0.5f, c.y - t.y * 0.5f), col, text);
      }
      break;
  }
}

}  // namespace blur
