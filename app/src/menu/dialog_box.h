// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: the pieces of the port's own full-screen windows, with the menu's font and colours. From nfsmw-nx
// (app/src/nfsmw/nfsmw_cuadro.h, StevensND, GPL-3.0).
#pragma once

#include "game_menu.h"
#include "game_menu_text.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

#include <imgui.h>
#include <rex/ui/imgui_dialog.h>

namespace nfscarbon {

class DialogBox : public rex::ui::ImGuiDialog {
 public:
  DialogBox(rex::ui::ImGuiDrawer* d, std::function<int()> language) : ImGuiDialog(d), language_(std::move(language)) {}
  ~DialogBox() override {
    if (open_) rex::ui::SetGameInputBlocked(false);
  }

 protected:
  static bool AnyButtonDown() {
    for (ImGuiKey k :
         {ImGuiKey_GamepadFaceDown, ImGuiKey_GamepadFaceRight, ImGuiKey_GamepadFaceUp, ImGuiKey_GamepadFaceLeft,
          ImGuiKey_GamepadDpadUp, ImGuiKey_GamepadDpadDown, ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight,
          ImGuiKey_GamepadL1, ImGuiKey_GamepadR1, ImGuiKey_GamepadL2, ImGuiKey_GamepadR2, ImGuiKey_GamepadStart,
          ImGuiKey_GamepadBack, ImGuiKey_GamepadL3, ImGuiKey_GamepadR3, ImGuiKey_Enter, ImGuiKey_Escape})
      if (ImGui::IsKeyDown(k)) return true;
    return false;
  }

  // The window, with the menu's font and colours. width: as a share of the screen (0: that of its texts).
  bool BeginBox(ImGuiIO& io, const char* id, ImVec2 pos, ImVec2 pivot, float width) {
    row_ = std::clamp(language_ ? language_() : 0, 0, int(blur::kMenuLanguages) - 1);
    style_ = blur::GameMenuLook(io);
    ImGui::PushFont(style_.font, style_.font_size);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, style_.back);
    ImGui::PushStyleColor(ImGuiCol_Border, style_.accent);
    ImGui::PushStyleColor(ImGuiCol_Text, style_.text);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.5f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(style_.font_size, style_.font_size * 0.7f));
    ImGui::SetNextWindowPos(pos, ImGuiCond_Always, pivot);
    if (width > 0) ImGui::SetNextWindowSize(ImVec2(std::floor(io.DisplaySize.x * width), 0.0f), ImGuiCond_Always);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove |
                                ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing;
    if (width <= 0) flags |= ImGuiWindowFlags_AlwaysAutoResize;
    const bool shows = ImGui::Begin(id, nullptr, flags);
    const ImVec2 at = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
    blur::GameMenuBackdrop(ImGui::GetWindowDrawList(), at, ImVec2(at.x + size.x, at.y + size.y), style_.font_size);
    return shows;
  }
  void EndBox() {
    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(3);
    ImGui::PopFont();
  }
  void Title(const std::string& t) {
    ImGui::PushStyleColor(ImGuiCol_Text, style_.accent);
    ImGui::TextWrapped("%s", t.c_str());
    ImGui::PopStyleColor();
  }
  void Small(const std::string& t, bool dim) {
    ImGui::PushFont(style_.small_font, style_.small_size);
    ImGui::PushStyleColor(ImGuiCol_Text, dim ? style_.dim : style_.text);
    ImGui::TextWrapped("%s", t.c_str());
    ImGui::PopStyleColor();
    ImGui::PopFont();
  }
  void Gap(float letters) { ImGui::Dummy(ImVec2(0, style_.font_size * letters)); }

  struct Button {
    const char* letter;
    ImGuiKey key, pc_key;
    const char* text;
    bool main;
  };
  // The buttons, on the right; if they do not fit on a line, one a line. Returns the one pressed (controller or
  // finger) or -1.
  int Buttons(const std::vector<Button>& buttons) {
    Gap(0.3f);
    ImFont* f = style_.small_font;
    const float px = style_.small_size, pad = px * 0.6f, height = px * 1.8f, gap = px * 0.6f;
    std::vector<std::string> t;
    std::vector<float> w;
    float total = -gap;
    for (const Button& b : buttons) {
      t.push_back(std::string(b.letter) + ": " + b.text);
      w.push_back(f->CalcTextSizeA(px, FLT_MAX, 0.0f, t.back().c_str()).x + 2 * pad);
      total += w.back() + gap;
    }
    const float width = ImGui::GetContentRegionAvail().x;
    const bool one_line = total <= width;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImDrawList* d = ImGui::GetWindowDrawList();
    int pressed = -1;
    float x = o.x + width - total, y = o.y;
    for (size_t i = 0; i < buttons.size(); ++i) {
      const ImVec2 a(one_line ? x : o.x + width - w[i], y), b(a.x + w[i], a.y + height);
      const ImU32 edge = ImGui::GetColorU32(style_.accent);
      if (buttons[i].main) d->AddRectFilled(a, b, edge, 4.0f);
      d->AddRect(a, b, edge, 4.0f);
      d->AddText(f, px, ImVec2(a.x + pad, a.y + (height - px) * 0.5f),
                 ImGui::GetColorU32(buttons[i].main ? ImVec4(0.02f, 0.05f, 0.03f, 1.0f) : style_.text),
                 t[i].c_str());
      if (one_line)
        x += w[i] + gap;
      else
        y += height + gap * 0.6f;
      if (released_ && (ImGui::IsKeyPressed(buttons[i].key, false) || ImGui::IsKeyPressed(buttons[i].pc_key, false) ||
                       (ImGui::IsMouseClicked(0) && ImGui::IsMouseHoveringRect(a, b, false))))
        pressed = int(i);
    }
    ImGui::Dummy(ImVec2(width, one_line ? height : y - o.y));
    return pressed;
  }

  std::function<int()> language_;
  blur::GameMenuStyle style_{};
  int row_ = 0;  // the language, in the order of game_menu_text.h
  bool open_ = false, closing_ = false, released_ = false;
};

}  // namespace nfscarbon
