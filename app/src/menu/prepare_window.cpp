// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: see prepare_window.h.
#include "prepare_window.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "dialog_box.h"
#include "../deko3d/carbon_d3d_app.h"

namespace nfscarbon::menu {
namespace {

using Texts = const char* const[blur::kMenuLanguages];  // in the order of game_menu_text.h

Texts kTitle = {
    "Preparing the shaders",
    "Préparation des shaders",
    "Shader werden vorbereitet",
    "Preparazione degli shader",
    "Preparando los shaders",
    "Przygotowywanie shaderów",
    "Подготовка шейдеров",
    "Preparando os shaders",
    "シェーダーを準備しています",
    "셰이더를 준비하는 중",
    "正在准备着色器",
    "正在準備著色器",
    "Shader'lar hazırlanıyor",
};
Texts kOnce = {
    "This happens once, so the game does not stutter while you play. It takes a minute or two; please do not close it.",
    "Une seule fois, pour que le jeu ne saccade pas ensuite. Cela prend une à deux minutes ; ne le fermez pas.",
    "Nur einmal nötig, damit das Spiel später nicht ruckelt. Das dauert ein bis zwei Minuten; bitte nicht beenden.",
    "Succede una volta sola, così il gioco non va a scatti. Ci vogliono uno o due minuti; non chiuderlo.",
    "Solo ocurre una vez, para que el juego no dé tirones después. Tarda uno o dos minutos; no lo cierres.",
    "Dzieje się to tylko raz, aby gra później się nie zacinała. Potrwa to minutę lub dwie; nie zamykaj gry.",
    "Это нужно один раз, чтобы игра потом не подтормаживала. Займёт одну-две минуты; не закрывайте игру.",
    "Só acontece uma vez, para o jogo não engasgar depois. Leva um ou dois minutos; não o feche.",
    "プレイ中のカクつきを防ぐため、最初の一度だけ行います。1～2分かかります。ゲームを閉じないでください。",
    "플레이 중 끊김을 막기 위해 처음 한 번만 진행됩니다. 1~2분 걸리니 게임을 종료하지 마세요.",
    "仅需进行一次，以免游戏时卡顿。大约需要一两分钟，请不要关闭游戏。",
    "僅需進行一次，以免遊戲時卡頓。大約需要一兩分鐘，請不要關閉遊戲。",
    "Bu yalnızca bir kez olur, oynarken takılma olmasın diye yapılır. Bir iki dakika sürer, lütfen oyunu kapatma.",
};

class Window final : public DialogBox {
 public:
  using DialogBox::DialogBox;
  bool WantsFrame() const override {
    unsigned done, total;
    return deko3d_app::Preparing(done, total);
  }

 protected:
  void OnDraw(ImGuiIO& io) override {
    unsigned done, total;
    if (!deko3d_app::Preparing(done, total)) return;
    total = std::max(1u, total);
    done = std::min(total, done);
    if (BeginBox(io, "##prepare", ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImVec2(0.5f, 0.5f), 0.62f)) {
      Title(kTitle[row_]);
      Gap(0.2f);
      Small(kOnce[row_], false);
      Gap(0.5f);
      const float width = ImGui::GetContentRegionAvail().x, height = std::floor(style_.font_size * 0.5f);
      const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + width, a.y + height);
      ImDrawList* d = ImGui::GetWindowDrawList();
      d->AddRectFilled(a, b, ImGui::GetColorU32(style_.accent_dark), height * 0.5f);
      const float filled = width * float(done) / float(total);
      if (filled >= height) d->AddRectFilled(a, ImVec2(a.x + filled, b.y), ImGui::GetColorU32(style_.accent), height * 0.5f);
      ImGui::Dummy(ImVec2(width, height));
      Gap(0.15f);
      char count[32];
      std::snprintf(count, sizeof(count), "%u / %u", done, total);
      Small(count, true);
    }
    EndBox();
  }
};

}  // namespace

rex::ui::ImGuiDialog* CreatePrepareWindow(rex::ui::ImGuiDrawer* drawer, std::function<int()> language) {
  return new Window(drawer, std::move(language));
}

std::string PrepareTexts() {
  std::string all;
  for (const auto* texts : {&kTitle, &kOnce})
    for (const char* t : *texts) all += t;
  return all;
}

}  // namespace nfscarbon::menu
