// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: achievements/names.toml for store apps on the console (PortZone).
//
// The runtime keeps the unlocks in <user data>/achievements/<TitleID>.toml (on the Switch
// sdmc:/switch/nfscarbon-nx/nfscarbon/achievements/), with ids and dates only. The names, texts and
// gamerscore are in the XDBF inside the player's default.xex, which a homebrew app cannot read there
// (encrypted and compressed). At each start, once the module is loaded, this writes them next to the
// unlock file in the format PortZone reads (docs/portzone-json.md, "Achievements"):
//
//   title_id = "XXXXXXXX"
//   [[achievements]]
//   id = 1
//   gamerscore = 10
//   label_english = "..."        description_english = "..."        locked_english = "..."
//   (and _german, _french, _spanish, _italian where the game has that language)
//
// The texts come from the player's own game at run time; nothing of the game is in this repository.
// The file is only rewritten when its content changes, so the card is not written at every start.

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/system/util/xdbf_utils.h>

REXCVAR_DEFINE_BOOL(nfscarbon_achievement_names, true, "Carbon",
                    "Write achievements/names.toml (names, texts, gamerscore) next to the unlock "
                    "file at start, for store apps such as PortZone");

namespace {

using rex::system::XLanguage;

struct Language {
  XLanguage id;
  const char* key;
};

// The languages PortZone reads (its xboxLanguage()).
constexpr std::array<Language, 5> kLanguages = {{
    {XLanguage::kEnglish, "english"},
    {XLanguage::kGerman, "german"},
    {XLanguage::kFrench, "french"},
    {XLanguage::kSpanish, "spanish"},
    {XLanguage::kItalian, "italian"},
}};

// A TOML basic string: quotes, backslashes and control characters escaped; UTF-8 kept as is.
std::string TomlString(std::string_view text) {
  std::string out;
  out.reserve(text.size() + 2);
  out += '"';
  for (const char ch : text) {
    const auto c = static_cast<unsigned char>(ch);
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20 || c == 0x7F) {
          out += fmt::format("\\u{:04X}", c);
        } else {
          out += ch;
        }
    }
  }
  out += '"';
  return out;
}

std::string ReadFile(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    return {};
  }
  return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

}  // namespace

void NfsCarbonWriteAchievementNames(rex::Runtime* runtime) {
  if (!REXCVAR_GET(nfscarbon_achievement_names) || runtime == nullptr ||
      runtime->kernel_state() == nullptr || runtime->user_data_root().empty()) {
    return;
  }
  auto* kernel_state = runtime->kernel_state();
  const rex::system::util::XdbfGameData db = kernel_state->title_xdbf();
  if (!db.is_valid()) {
    REXLOG_WARN("[achievements] the title has no XDBF: names.toml not written");
    return;
  }
  const auto entries = db.GetAchievements();
  if (entries.empty()) {
    REXLOG_WARN("[achievements] the XDBF lists no achievements: names.toml not written");
    return;
  }

  // Only the languages the game has (its title string exists in that language).
  std::string languages;
  std::array<bool, kLanguages.size()> present{};
  for (size_t i = 0; i < kLanguages.size(); ++i) {
    present[i] = !db.title(kLanguages[i].id).empty();
    if (present[i]) {
      languages += languages.empty() ? "" : ", ";
      languages += kLanguages[i].key;
    }
  }

  std::string content = "# Achievement names, texts and gamerscore from the game's XDBF,\n"
                        "# written by nfscarbon-nx at start for store apps (PortZone).\n";
  content += fmt::format("title_id = \"{:08X}\"\n", kernel_state->title_id());
  uint32_t total_gamerscore = 0;
  for (const auto& entry : entries) {
    const uint16_t id = entry.id;
    const uint16_t gamerscore = entry.gamerscore;
    total_gamerscore += gamerscore;
    content += fmt::format("\n[[achievements]]\nid = {}\ngamerscore = {}\n", id, gamerscore);
    for (size_t i = 0; i < kLanguages.size(); ++i) {
      if (!present[i]) {
        continue;
      }
      const std::pair<const char*, uint16_t> fields[] = {
          {"label", entry.label_id},
          {"description", entry.description_id},
          {"locked", entry.unachieved_id},
      };
      for (const auto& [field, string_id] : fields) {
        const std::string text = db.GetStringTableEntry(kLanguages[i].id, string_id);
        if (!text.empty()) {
          content += fmt::format("{}_{} = {}\n", field, kLanguages[i].key, TomlString(text));
        }
      }
    }
  }

  const std::filesystem::path dir = runtime->user_data_root() / "achievements";
  const std::filesystem::path path = dir / "names.toml";
  if (ReadFile(path) == content) {
    REXLOG_INFO("[achievements] names.toml up to date ({} achievements, {} G, languages: {})",
                entries.size(), total_gamerscore, languages);
    return;
  }

  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  if (ec) {
    REXLOG_WARN("[achievements] cannot create {}: {}", rex::path_to_utf8(dir), ec.message());
    return;
  }
  std::filesystem::path temporary = path;
  temporary += ".tmp";
  {
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    if (!file || !file.write(content.data(), std::streamsize(content.size()))) {
      REXLOG_WARN("[achievements] cannot write {}", rex::path_to_utf8(temporary));
      return;
    }
  }
  std::filesystem::remove(path, ec);
  ec.clear();
  std::filesystem::rename(temporary, path, ec);
  if (ec) {
    REXLOG_WARN("[achievements] cannot rename {} to names.toml: {}", rex::path_to_utf8(temporary),
                ec.message());
    return;
  }
  REXLOG_INFO("[achievements] wrote {} ({} achievements, {} G, languages: {})",
              rex::path_to_utf8(path), entries.size(), total_gamerscore, languages);
}
