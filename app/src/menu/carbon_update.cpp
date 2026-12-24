// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: the new version's notice and the update from the console (carbon_update.h). After nfsmw-nx's
// nfsmw_actualizacion.cpp (StevensND, GPL-3.0), with this port's releases: one zip an edition.
//
//   - Shortly after the start a thread below the game's asks the GitHub API for the latest published version. Without a
//     network, without an answer or with nothing new, nothing is shown.
//   - The notice stays 20 seconds. L + R + D-pad down opens the card; nothing is downloaded until "Update" is pressed.
//   - This edition's zip (nfscarbon-nx-<edition>.zip: nfscarbon.nro and nfscarbon.toml) is downloaded to a separate file
//     and only used if its SHA-256 is the one GitHub publishes and the program unpacks with the checksum the zip gives.
//     Until then the installed one is not touched. Then: installed -> .old, new -> installed (two renames). The .old goes
//     once the new version has run for a minute.
//   - nfscarbon.toml: the new version's, with what the player had changed (MergeToml). The previous one, in .old.
//   - Saves, the shader files and game_root are not touched.
//
// The news come in the release text, in a comment GitHub does not show:
//   <!-- nfscarbon-nx-news
//   {"en": ["..."], "tr": ["..."]}
//   -->
// Without it, the first lines of the text that start with a dash.
//   - The game's shaders are not in the NRO (deko3d_glsl.bin). A version that changes them says so in that same comment
//     with "shaders": N, and then the card downloads nothing and sends the player to the installer page. When the shaders
//     change, raise kShaders and put it in the notes.
#include "carbon_update.h"

#include "dialog_box.h"
#include "game_menu.h"
#include "game_menu_text.h"
#include "shipped_toml.h"  // kShippedToml (app/CMakeLists.txt, from app/nfscarbon.toml)

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>
#include <vector>

#include <imgui.h>
#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging.h>
#include <rex/ui/imgui_dialog.h>

#if NFSCARBON_UPDATER
#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <switch.h>
#include <sys/statvfs.h>
#include <zlib.h>
#endif

REXCVAR_DEFINE_BOOL(update_check, true, "Carbon", "Looks for a new version of the port on GitHub at the start");
REXCVAR_DEFINE_STRING(update_skip, "", "Carbon",
                      "The version whose notice is not shown (\"Don't notify me about this version\")");
REXCVAR_DEFINE_STRING(update_url, "https://api.github.com/repos/Kaays/nfscarbon-nx/releases/latest", "Carbon",
                      "Where the latest version is read from (GitHub's releases API; a path on the SD card, to test)");

namespace nfscarbon::update {
namespace {

namespace fs = std::filesystem;

// ---- Texts: en fr de it es pl ru pt ja ko zh-Hans zh-Hant tr (game_menu_text.h) ----
enum {
  T_AVAILABLE, T_YOURS, T_PRESS, T_NEWS, T_DOWNLOAD, T_SKIP, T_NOT_NOW, T_UPDATE, T_DOWNLOADING, T_CANCEL,
  T_READY, T_REOPEN, T_KEEP_PLAYING, T_CLOSE_GAME, T_FAILED, T_FAILED_HELP, T_RETRY, T_BACK, T_WEB, T_COUNT
};
const char* const kTexts[T_COUNT][blur::kMenuLanguages] = {
    {"A new version is available: %s", "Une nouvelle version est disponible : %s", "Eine neue Version ist verfügbar: %s",
     "È disponibile una nuova versione: %s", "Hay una nueva versión disponible: %s", "Dostępna jest nowa wersja: %s",
     "Доступна новая версия: %s", "Há uma nova versão disponível: %s", "新しいバージョンがあります: %s",
     "새 버전이 있습니다: %s", "有新版本可用：%s", "有新版本可用：%s",
     "Yeni bir sürüm var: %s"},
    {"You have version %s.", "Vous avez la version %s.", "Du hast Version %s.", "Hai la versione %s.",
     "Tienes la versión %s.", "Masz wersję %s.", "У вас версия %s.", "Você tem a versão %s.",
     "現在のバージョンは %s です。", "현재 버전은 %s입니다.", "您当前的版本是 %s。", "您目前的版本是 %s。",
     "Sizdeki sürüm: %s."},
    {"Press L + R + Down to update", "Appuyez sur L + R + Bas pour mettre à jour",
     "Drücke L + R + Unten zum Aktualisieren", "Premi L + R + Giù per aggiornare", "Pulsa L + R + Abajo para actualizar",
     "Naciśnij L + R + W dół, aby zaktualizować", "Нажмите L + R + Вниз, чтобы обновить",
     "Pressione L + R + Baixo para atualizar", "L + R + 下を押して更新", "L + R + 아래를 눌러 업데이트",
     "按 L + R + 下 更新", "按 L + R + 下 更新",
     "Güncellemek için L + R + Aşağı"},
    {"What's new", "Nouveautés", "Neuerungen", "Novità", "Novedades", "Co nowego", "Что нового", "Novidades", "新機能",
     "새로운 기능", "新内容", "新內容",
     "Yenilikler"},
    {"Download: %d MB. Your saves and settings are kept.",
     "Téléchargement : %d Mo. Vos sauvegardes et réglages sont conservés.",
     "Download: %d MB. Deine Spielstände und Einstellungen bleiben erhalten.",
     "Download: %d MB. Salvataggi e impostazioni vengono mantenuti.",
     "Descarga: %d MB. Tus partidas y ajustes se conservan.",
     "Pobieranie: %d MB. Zapisy i ustawienia zostaną zachowane.",
     "Загрузка: %d МБ. Сохранения и настройки останутся.",
     "Download: %d MB. Seus saves e ajustes são mantidos.",
     "ダウンロード: %d MB。セーブデータと設定はそのまま残ります。",
     "다운로드: %d MB. 저장 데이터와 설정은 그대로 유지됩니다.", "下载：%d MB。您的存档和设置都会保留。",
     "下載：%d MB。您的存檔和設定都會保留。",
     "İndirme: %d MB. Kayıtlarınız ve ayarlarınız korunur."},
    {"Don't notify me about this version", "Ne plus signaler cette version", "Für diese Version nicht mehr melden",
     "Non avvisare per questa versione", "No avisar de esta versión", "Nie powiadamiaj o tej wersji",
     "Не сообщать об этой версии", "Não avisar sobre esta versão", "このバージョンは通知しない",
     "이 버전은 알리지 않기", "不再提示此版本", "不再提示此版本",
     "Bu sürüm için bir daha bildirme"},
    {"Not now", "Pas maintenant", "Nicht jetzt", "Non ora", "Ahora no", "Nie teraz", "Не сейчас", "Agora não",
     "今はしない", "나중에", "以后再说", "以後再說",
     "Şimdi değil"},
    {"Update", "Mettre à jour", "Aktualisieren", "Aggiorna", "Actualizar", "Aktualizuj", "Обновить", "Atualizar", "更新",
     "업데이트", "更新", "更新",
     "Güncelle"},
    {"Downloading version %s", "Téléchargement de la version %s", "Version %s wird heruntergeladen",
     "Download della versione %s", "Descargando la versión %s", "Pobieranie wersji %s", "Загрузка версии %s",
     "Baixando a versão %s", "バージョン %s をダウンロード中", "버전 %s 다운로드 중", "正在下载版本 %s",
     "正在下載版本 %s",
     "%s sürümü indiriliyor"},
    {"Cancel", "Annuler", "Abbrechen", "Annulla", "Cancelar", "Anuluj", "Отмена", "Cancelar", "キャンセル", "취소",
     "取消", "取消",
     "İptal"},
    {"Version %s is ready", "La version %s est prête", "Version %s ist bereit", "La versione %s è pronta",
     "La versión %s está lista", "Wersja %s jest gotowa", "Версия %s готова", "A versão %s está pronta",
     "バージョン %s の準備ができました", "버전 %s 준비 완료", "版本 %s 已就绪", "版本 %s 已就緒",
     "%s sürümü hazır"},
    {"Close the game and open it again to finish updating.", "Fermez le jeu et rouvrez-le pour terminer la mise à jour.",
     "Schließe das Spiel und öffne es erneut, um die Aktualisierung abzuschließen.",
     "Chiudi il gioco e riaprilo per completare l'aggiornamento.",
     "Cierra y vuelve a abrir el juego para terminar de actualizar.",
     "Zamknij grę i otwórz ją ponownie, aby dokończyć aktualizację.",
     "Закройте игру и откройте её снова, чтобы завершить обновление.",
     "Feche o jogo e abra-o novamente para concluir a atualização.",
     "ゲームを終了してもう一度起動すると、更新が完了します。", "게임을 종료하고 다시 실행하면 업데이트가 완료됩니다.",
     "关闭并重新打开游戏即可完成更新。", "關閉並重新開啟遊戲即可完成更新。",
     "Güncellemeyi bitirmek için oyunu kapatıp yeniden açın."},
    {"Keep playing", "Continuer à jouer", "Weiterspielen", "Continua a giocare", "Seguir jugando", "Graj dalej",
     "Продолжить игру", "Continuar jogando", "ゲームを続ける", "계속 플레이", "继续游戏", "繼續遊戲",
     "Oynamaya devam et"},
    {"Close the game", "Fermer le jeu", "Spiel schließen", "Chiudi il gioco", "Cerrar el juego", "Zamknij grę",
     "Закрыть игру", "Fechar o jogo", "ゲームを終了", "게임 종료", "关闭游戏", "關閉遊戲",
     "Oyunu kapat"},
    {"The update could not be completed", "La mise à jour n'a pas pu être effectuée",
     "Die Aktualisierung ist fehlgeschlagen", "Impossibile completare l'aggiornamento", "No se ha podido actualizar",
     "Nie udało się zaktualizować", "Не удалось обновить", "Não foi possível atualizar", "更新できませんでした",
     "업데이트하지 못했습니다", "更新失败", "更新失敗",
     "Güncelleme tamamlanamadı"},
    {"Your version has not been changed. Check the connection and the free space on the SD card.",
     "Votre version n'a pas été modifiée. Vérifiez la connexion et l'espace libre de la carte SD.",
     "Deine Version wurde nicht verändert. Prüfe die Verbindung und den freien Speicher der SD-Karte.",
     "La tua versione non è stata modificata. Controlla la connessione e lo spazio libero sulla scheda SD.",
     "Tu versión sigue igual que antes. Comprueba la conexión y el espacio libre de la tarjeta SD.",
     "Twoja wersja nie została zmieniona. Sprawdź połączenie i wolne miejsce na karcie SD.",
     "Ваша версия не изменилась. Проверьте соединение и свободное место на карте SD.",
     "Sua versão não foi alterada. Verifique a conexão e o espaço livre do cartão SD.",
     "現在のバージョンは変更されていません。接続と SD カードの空き容量を確認してください。",
     "현재 버전은 그대로입니다. 연결 상태와 SD 카드의 남은 공간을 확인하세요.",
     "您的版本没有改变。请检查网络连接和 SD 卡的剩余空间。", "您的版本沒有改變。請檢查網路連線和 SD 卡的剩餘空間。",
     "Sürümünüz değişmedi. Bağlantıyı ve SD karttaki boş alanı denetleyin."},
    {"Try again", "Réessayer", "Erneut versuchen", "Riprova", "Reintentar", "Spróbuj ponownie", "Повторить",
     "Tentar novamente", "再試行", "다시 시도", "重试", "重試",
     "Yeniden dene"},
    {"Back", "Retour", "Zurück", "Indietro", "Volver", "Wróć", "Назад", "Voltar", "戻る", "뒤로", "返回", "返回",
     "Geri"},
    {"This version needs new shader files. Update it with the web installer: %s",
     "Cette version nécessite de nouveaux fichiers de shaders. Mettez-la à jour avec l'installateur web : %s",
     "Diese Version braucht neue Shader-Dateien. Aktualisiere sie mit dem Web-Installer: %s",
     "Questa versione richiede nuovi file degli shader. Aggiornala con l'installer web: %s",
     "Esta versión necesita archivos de shaders nuevos. Actualízala con el instalador web: %s",
     "Ta wersja wymaga nowych plików shaderów. Zaktualizuj ją instalatorem internetowym: %s",
     "Этой версии нужны новые файлы шейдеров. Обновите её через веб-установщик: %s",
     "Esta versão precisa de novos arquivos de shaders. Atualize-a com o instalador web: %s",
     "このバージョンには新しいシェーダーファイルが必要です。Web インストーラーで更新してください: %s",
     "이 버전에는 새 셰이더 파일이 필요합니다. 웹 설치 프로그램으로 업데이트하세요: %s",
     "此版本需要新的着色器文件。请使用网页安装程序更新：%s", "此版本需要新的著色器檔案。請使用網頁安裝程式更新：%s",
     "Bu sürüm yeni shader dosyaları istiyor. Web kurulum sayfasıyla güncelleyin: %s"},
};
[[maybe_unused]] const char* const kCodes[blur::kMenuLanguages] = {
    "en", "fr", "de", "it", "es", "pl", "ru", "pt", "ja", "ko", "zh-Hans", "zh-Hant", "tr"};

// The shaders (deko3d_glsl.bin) this version reads. Raise it when they change, and put it in the release notes.
constexpr int kShaders = 1;
constexpr const char* kWeb = "kaays.github.io/nfscarbon-nx";

template <typename V>
std::string With(const char* format, V value) {
  char b[512];
  std::snprintf(b, sizeof(b), format, value);
  return b;
}

// ---- What the thread and the window share ----
enum class Phase { kNothing, kAvailable, kDownloading, kReady, kFailed };
struct Release {
  std::string version, url, sha;
  uint64_t bytes = 0;
  int shaders = kShaders;
  std::vector<std::string> news[blur::kMenuLanguages];
};
std::mutex g_mutex;  // g_release (it does not change after kAvailable) and the request
std::condition_variable g_changed;
Release g_release;
bool g_requested = false;
std::atomic<Phase> g_phase{Phase::kNothing};
std::atomic<uint64_t> g_downloaded{0};
std::atomic<bool> g_cancel{false};
std::atomic<bool> g_open{false};  // L + R + Down
std::atomic<bool> g_skipped{false};
fs::path g_config;

#if NFSCARBON_UPDATER
std::thread g_thread;  // kept: on the Switch a detached thread closes the game

constexpr uint64_t kLargestZip = 200ull << 20;
constexpr uint64_t kLargestProgram = 400ull << 20;

std::string Hex(const uint8_t* d, size_t n) {
  std::string s;
  char b[3];
  for (size_t i = 0; i < n; ++i) {
    std::snprintf(b, sizeof(b), "%02x", d[i]);
    s += b;
  }
  return s;
}

std::string Sha(Sha256Context& s) {
  uint8_t h[SHA256_HASH_SIZE];
  sha256ContextGetHash(&s, h);
  return Hex(h, sizeof(h));
}

struct Target {
  FILE* file = nullptr;
  std::string* text = nullptr;
  Sha256Context sha{};
  uint64_t bytes = 0, limit = 0;
  bool counted = false, full = false;
};

size_t Receive(char* p, size_t size, size_t n, void* user) {
  auto& t = *static_cast<Target*>(user);
  const size_t bytes = size * n;
  if (t.bytes + bytes > t.limit) return 0;
  if (t.text) t.text->append(p, bytes);
  if (t.file && std::fwrite(p, 1, bytes, t.file) != bytes) {
    t.full = true;
    return 0;
  }
  sha256ContextUpdate(&t.sha, p, bytes);
  t.bytes += bytes;
  if (t.counted) g_downloaded.store(t.bytes, std::memory_order_relaxed);
  return bytes;
}

int Progress(void*, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
  return g_cancel.load(std::memory_order_relaxed) ? 1 : 0;
}

bool StartNetwork() {
  static const bool ok = [] {
    const Result r = socketInitializeDefault();
    const CURLcode c = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (R_FAILED(r) || c != CURLE_OK) REXLOG_INFO("[update] no network (sockets 0x{:X}, curl {})", r, int(c));
    return R_SUCCEEDED(r) && c == CURLE_OK;
  }();
  return ok;
}

bool Fetch(const std::string& url, Target& t, long seconds, std::string& error) {
  sha256ContextCreate(&t.sha);
  if (!url.empty() && url[0] == '/') {  // a file on the SD card: only to test without a published version
    FILE* f = std::fopen(url.c_str(), "rb");
    if (!f) {
      error = "cannot open " + url;
      return false;
    }
    std::vector<char> b(256 * 1024);
    bool ok = true;
    for (size_t n; ok && (n = std::fread(b.data(), 1, b.size(), f)) > 0;)
      ok = !g_cancel.load(std::memory_order_relaxed) && Receive(b.data(), 1, n, &t) == n;
    std::fclose(f);
    if (!ok) error = "the read was cut";
    return ok;
  }
  if (!StartNetwork()) {
    error = "the console's network does not start";
    return false;
  }
  CURL* c = curl_easy_init();
  if (!c) {
    error = "curl does not start";
    return false;
  }
  curl_easy_setopt(c, CURLOPT_URL, url.c_str());
  curl_easy_setopt(c, CURLOPT_USERAGENT, "nfscarbon-nx");
  curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
  curl_easy_setopt(c, CURLOPT_PROTOCOLS, long(CURLPROTO_HTTPS));
  curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS, long(CURLPROTO_HTTPS));
  curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
  curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 10L);
  if (seconds) curl_easy_setopt(c, CURLOPT_TIMEOUT, seconds);
  curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1024L);  // less than 1 KB/s for 30 s: cut
  curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 30L);
  curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, Receive);
  curl_easy_setopt(c, CURLOPT_WRITEDATA, &t);
  curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, Progress);
  const CURLcode r = curl_easy_perform(c);
  long code = 0;
  curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
  curl_easy_cleanup(c);
  if (r != CURLE_OK) {
    error = t.full ? "the SD card cannot be written"
                   : std::string(curl_easy_strerror(r)) + " (code " + std::to_string(code) + ")";
    return false;
  }
  return true;
}

// ---- The published version ----
std::string WithoutMarks(std::string s) {
  for (const char* m : {"**", "`"})
    for (size_t p; (p = s.find(m)) != std::string::npos;) s.erase(p, std::strlen(m));
  for (size_t a = 0; (a = s.find('[', a)) != std::string::npos;) {  // [text](link) -> text
    const size_t b = s.find("](", a), c = b == std::string::npos ? b : s.find(')', b);
    if (c == std::string::npos) break;
    s = s.substr(0, a) + s.substr(a + 1, b - a - 1) + s.substr(c + 1);
  }
  return s;
}

void ReadNews(const std::string& text, Release& p) {
  constexpr const char* kMark = "<!-- nfscarbon-nx-news";
  constexpr size_t kMost = 6;
  const size_t a = text.find(kMark);
  if (a != std::string::npos) {
    const size_t b = a + std::strlen(kMark), c = text.find("-->", b);
    const auto j = nlohmann::json::parse(text.substr(b, c == std::string::npos ? c : c - b), nullptr, false);
    if (j.is_object()) {
      if (const auto s = j.find("shaders"); s != j.end() && s->is_number_integer()) p.shaders = s->get<int>();
      for (int i = 0; i < blur::kMenuLanguages; ++i) {
        const auto it = j.find(kCodes[i]);
        if (it == j.end() || !it->is_array()) continue;
        for (const auto& n : *it)
          if (n.is_string() && p.news[i].size() < kMost) p.news[i].push_back(n.get<std::string>());
      }
      if (!p.news[0].empty()) return;
    }
  }
  size_t begin = 0;
  while (begin < text.size() && p.news[0].size() < kMost) {
    size_t end = text.find('\n', begin);
    if (end == std::string::npos) end = text.size();
    std::string l = text.substr(begin, end - begin);
    begin = end + 1;
    while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
    if (l.rfind("- ", 0) == 0 || l.rfind("* ", 0) == 0) p.news[0].push_back(WithoutMarks(l.substr(2)));
  }
}

bool ReadRelease(const std::string& json, Release& p, std::string& error) {
  const auto j = nlohmann::json::parse(json, nullptr, false);
  if (!j.is_object()) {
    error = "the answer is not a version's";
    return false;
  }
  const auto text = [](const nlohmann::json& o, const char* k) {
    const auto it = o.find(k);
    return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
  };
  p = Release{};
  p.version = text(j, "tag_name");
  if (!p.version.empty() && (p.version[0] == 'v' || p.version[0] == 'V')) p.version.erase(0, 1);
  const auto assets = j.find("assets");
  if (assets != j.end() && assets->is_array()) {
    for (const auto& a : *assets) {
      if (!a.is_object() || text(a, "name") != "nfscarbon-nx-" NFSCARBON_REGION_NAME ".zip") continue;
      const std::string sha = text(a, "digest"), url = text(a, "browser_download_url");
      const auto size = a.find("size");
      const uint64_t bytes = size != a.end() && size->is_number_unsigned() ? size->get<uint64_t>() : 0;
      if (sha.rfind("sha256:", 0) != 0 || sha.size() != 7 + 64 || url.empty() || !bytes) continue;
      p.url = url, p.sha = sha.substr(7), p.bytes = bytes;
    }
  }
  ReadNews(text(j, "body"), p);
  return true;
}

// ---- The zip ----
uint32_t Le(const uint8_t* p, int n) {
  uint32_t v = 0;
  for (int i = n; i-- > 0;) v = v << 8 | p[i];
  return v;
}

struct ZipEntry {
  uint64_t data = 0, packed = 0, size = 0;
  uint32_t crc = 0;
  int method = -1;  // 0 stored, 8 deflated
};

// The entry with this name (without its folders), from the archive's own list at the end.
bool FindInZip(FILE* f, const std::string& name, ZipEntry& entry) {
  if (std::fseek(f, 0, SEEK_END) != 0) return false;
  const long size = std::ftell(f);
  if (size < 22) return false;
  std::vector<uint8_t> tail(size_t(std::min<long>(size, 65557)));
  if (std::fseek(f, size - long(tail.size()), SEEK_SET) != 0 || std::fread(tail.data(), 1, tail.size(), f) != tail.size())
    return false;
  size_t end = std::string::npos;
  for (size_t i = tail.size() - 22 + 1; i-- > 0;)
    if (Le(&tail[i], 4) == 0x06054B50u) {
      end = i;
      break;
    }
  if (end == std::string::npos) return false;
  const uint32_t list_size = Le(&tail[end + 12], 4), list_at = Le(&tail[end + 16], 4);
  if (uint64_t(list_at) + list_size > uint64_t(size) || list_size > (1u << 20)) return false;
  std::vector<uint8_t> list(list_size);
  if (std::fseek(f, long(list_at), SEEK_SET) != 0 || std::fread(list.data(), 1, list.size(), f) != list.size())
    return false;
  for (size_t at = 0; at + 46 <= list.size();) {
    const uint8_t* e = &list[at];
    if (Le(e, 4) != 0x02014B50u) return false;
    const size_t n = Le(e + 28, 2), next = at + 46 + n + Le(e + 30, 2) + Le(e + 32, 2);
    if (next > list.size()) return false;
    std::string here(reinterpret_cast<const char*>(e + 46), n);
    if (const size_t slash = here.rfind('/'); slash != std::string::npos) here.erase(0, slash + 1);
    if (here == name) {
      uint8_t local[30];
      const uint32_t header = Le(e + 42, 4);
      if (std::fseek(f, long(header), SEEK_SET) != 0 || std::fread(local, 1, 30, f) != 30 ||
          Le(local, 4) != 0x04034B50u)
        return false;
      entry.method = int(Le(e + 10, 2));
      entry.crc = Le(e + 16, 4);
      entry.packed = Le(e + 20, 4);
      entry.size = Le(e + 24, 4);
      entry.data = uint64_t(header) + 30 + Le(local + 26, 2) + Le(local + 28, 2);
      return (entry.method == 0 || entry.method == 8) && entry.data + entry.packed <= uint64_t(size);
    }
    at = next;
  }
  return false;
}

// Unpacked into out (a file) or text, with its size and checksum checked.
bool Unpack(FILE* f, const ZipEntry& entry, FILE* out, std::string* text, uint64_t limit) {
  if (entry.size > limit || std::fseek(f, long(entry.data), SEEK_SET) != 0) return false;
  std::vector<uint8_t> in(256 * 1024), made(512 * 1024);
  uint32_t crc = uint32_t(crc32(0, nullptr, 0));
  uint64_t left = entry.packed, written = 0;
  const auto put = [&](const uint8_t* p, size_t n) {
    crc = uint32_t(crc32(crc, p, uInt(n)));
    written += n;
    if (written > entry.size) return false;
    if (text) text->append(reinterpret_cast<const char*>(p), n);
    return !out || std::fwrite(p, 1, n, out) == n;
  };
  z_stream z{};
  if (entry.method == 8 && inflateInit2(&z, -MAX_WBITS) != Z_OK) return false;
  bool ok = true, done = entry.method == 0;
  while (ok && left > 0 && !g_cancel.load(std::memory_order_relaxed)) {
    const size_t n = std::fread(in.data(), 1, size_t(std::min<uint64_t>(left, in.size())), f);
    if (n == 0) break;
    left -= n;
    if (entry.method == 0) {
      ok = put(in.data(), n);
      continue;
    }
    z.next_in = in.data();
    z.avail_in = uInt(n);
    while (ok && !done && z.avail_in > 0) {
      z.next_out = made.data();
      z.avail_out = uInt(made.size());
      const int r = inflate(&z, Z_NO_FLUSH);
      done = r == Z_STREAM_END;
      ok = (r == Z_OK || done) && put(made.data(), made.size() - z.avail_out);
    }
    if (done) break;
  }
  // What the last call left inside: at most one window, given out with no more input.
  while (ok && !done && left == 0 && entry.method == 8) {
    z.next_out = made.data();
    z.avail_out = uInt(made.size());
    const int r = inflate(&z, Z_FINISH);
    done = r == Z_STREAM_END;
    const size_t n = made.size() - z.avail_out;
    ok = (r == Z_OK || r == Z_BUF_ERROR || done) && (n > 0 || done) && put(made.data(), n);
  }
  if (entry.method == 8) inflateEnd(&z);
  return ok && done && written == entry.size && crc == entry.crc;
}

// ---- The files ----
fs::path Plus(const fs::path& p, const char* suffix) { return fs::path(p.string() + suffix); }

bool WriteText(const fs::path& p, const std::string& text) {
  FILE* f = std::fopen(p.c_str(), "wb");
  if (!f) return false;
  const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
  return std::fclose(f) == 0 && ok;
}

std::string ReadText(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return in ? std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()) : std::string();
}

// fresh -> current, with the current one kept in .old. If the second rename fails, the first is undone.
bool Swap(const fs::path& current, const fs::path& fresh, std::string& error) {
  std::error_code ec;
  const fs::path old = Plus(current, ".old");
  const bool had = fs::exists(current, ec);
  if (had) {
    fs::remove(old, ec);
    fs::rename(current, old, ec);
    if (ec) {
      error = "cannot set aside " + current.filename().string() + ": " + ec.message();
      return false;
    }
  }
  fs::rename(fresh, current, ec);
  if (!ec) return true;
  error = "cannot put " + current.filename().string() + ": " + ec.message();
  if (had) {
    std::error_code ec2;
    fs::rename(old, current, ec2);
  }
  return false;
}

// What was written to the SD card is what the zip holds, and a program.
bool CheckProgram(const fs::path& p, const ZipEntry& entry) {
  FILE* f = std::fopen(p.c_str(), "rb");
  if (!f) return false;
  std::vector<uint8_t> b(512 * 1024);
  uint32_t crc = uint32_t(crc32(0, nullptr, 0));
  uint64_t size = 0;
  char magic[4] = {};
  for (size_t n; (n = std::fread(b.data(), 1, b.size(), f)) > 0; size += n) {
    if (size == 0 && n >= 20) std::memcpy(magic, b.data() + 16, 4);
    crc = uint32_t(crc32(crc, b.data(), uInt(n)));
  }
  std::fclose(f);
  return size == entry.size && crc == entry.crc && std::memcmp(magic, "NRO0", 4) == 0;
}

bool DownloadZip(const Release& p, const fs::path& zip, std::string& error) {
  Target t;
  t.file = std::fopen(zip.c_str(), "wb");
  if (!t.file) {
    error = "the SD card cannot be written";
    return false;
  }
  std::vector<char> buffer(512 * 1024);
  std::setvbuf(t.file, buffer.data(), _IOFBF, buffer.size());
  t.limit = p.bytes;
  t.counted = true;
  const bool got = Fetch(p.url, t, 0, error);
  const bool closed = std::fclose(t.file) == 0;
  if (!got) return false;
  if (!closed) {
    error = "the SD card cannot be written";
    return false;
  }
  if (t.bytes != p.bytes || Sha(t.sha) != p.sha) {
    error = "the download is not the published file (" + std::to_string(t.bytes) + " bytes)";
    return false;
  }
  return true;
}

bool UnpackProgram(const fs::path& zip, const fs::path& program, std::string& toml, std::string& error) {
  FILE* f = std::fopen(zip.c_str(), "rb");
  ZipEntry nro, settings;
  bool ok = f && FindInZip(f, "nfscarbon.nro", nro);
  if (!ok) {
    error = "no nfscarbon.nro in the zip";
  } else {
    FILE* out = std::fopen(program.c_str(), "wb");
    ok = out && Unpack(f, nro, out, nullptr, kLargestProgram);
    ok = out && std::fclose(out) == 0 && ok;
    if (ok && FindInZip(f, "nfscarbon.toml", settings) && !Unpack(f, settings, nullptr, &toml, 1 << 20)) toml.clear();
    ok = ok && CheckProgram(program, nro);
    if (!ok) error = "the program does not unpack whole";
  }
  if (f) std::fclose(f);
  return ok;
}

bool Update(const Release& p, std::string& error) {
  const fs::path nro = rex::filesystem::GetExecutablePath();
  const fs::path fresh = Plus(nro, ".new"), zip = Plus(nro, ".zip");
  std::error_code ec;
  if (nro.empty() || !fs::exists(nro, ec)) {
    error = "where the program is, is not known";
    return false;
  }
  struct statvfs sd {};
  if (statvfs("sdmc:/", &sd) == 0 && uint64_t(sd.f_bavail) * sd.f_frsize < p.bytes * 6 + (16ull << 20)) {
    error = "no room on the SD card";
    return false;
  }
  std::string toml;
  bool ok = DownloadZip(p, zip, error) && UnpackProgram(zip, fresh, toml, error);
  if (ok && g_cancel.load(std::memory_order_relaxed)) {
    error = "cancelled";
    ok = false;
  }
  ok = ok && Swap(nro, fresh, error);
  fs::remove(zip, ec);
  if (!ok) {
    fs::remove(fresh, ec);
    return false;
  }
  REXLOG_INFO("[update] {} put ({}); the one before, in .old", nro.string(), p.version);
  if (!toml.empty()) {
    const fs::path fresh_toml = Plus(g_config, ".new");
    std::string e = "cannot be written";
    if (WriteText(fresh_toml, MergeToml(toml, ReadText(g_config), kShippedToml)) && Swap(g_config, fresh_toml, e)) {
      REXLOG_INFO("[update] {} put, with the player's changes", g_config.string());
    } else {  // the old one works for the new version: what it lacks takes its default
      REXLOG_WARN("[update] {} stays as it was: {}", g_config.string(), e);
    }
  }
  return true;
}

void RemoveLeftovers() {
  const fs::path nro = rex::filesystem::GetExecutablePath();
  for (const fs::path& f : {Plus(nro, ".old"), Plus(nro, ".new"), Plus(nro, ".zip"), Plus(g_config, ".new")}) {
    std::error_code ec;
    if (fs::remove(f, ec)) REXLOG_INFO("[update] removed {}", f.string());
  }
}

void ThreadMain() {
  svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3B);  // below the game's threads
  svcSetThreadCoreMask(CUR_THREAD_HANDLE, 3, 1u << 3);  // the system's core, where the process has it
  std::this_thread::sleep_for(std::chrono::seconds(20));
  Release p;
  std::string error, json;
  bool answered = false;
  for (int attempt = 0; attempt < 2 && !answered; ++attempt) {
    if (attempt) std::this_thread::sleep_for(std::chrono::seconds(20));
    Target t;
    json.clear();
    t.text = &json;
    t.limit = 1 << 20;
    answered = Fetch(REXCVAR_GET(update_url), t, 15, error) && ReadRelease(json, p, error);
    if (!answered) REXLOG_INFO("[update] the latest version cannot be asked for: {}", error);
  }
  const bool later = answered && LaterVersion(p.version, NFSCARBON_VERSION);
  const bool usable = !p.url.empty() && p.bytes <= kLargestZip;
  if (answered) {
    REXLOG_INFO("[update] installed {}, published {}: {}", NFSCARBON_VERSION, p.version,
                !later    ? "up to date"
                : !usable ? "new, but without a zip of this edition that can be checked"
                          : "new");
  }
  if (later && usable) {
    g_skipped.store(REXCVAR_GET(update_skip) == p.version, std::memory_order_relaxed);
    {
      std::lock_guard<std::mutex> l(g_mutex);
      g_release = p;
    }
    g_phase.store(Phase::kAvailable, std::memory_order_release);
  }
  // This version has run for a minute: the previous one (and what an unfinished download left) is no longer needed.
  {
    std::unique_lock<std::mutex> l(g_mutex);
    g_changed.wait_for(l, std::chrono::seconds(40), [] { return g_requested; });
  }
  RemoveLeftovers();
  if (!later || !usable) return;
  for (;;) {
    {
      std::unique_lock<std::mutex> l(g_mutex);
      g_changed.wait(l, [] { return g_requested; });
      g_requested = false;
    }
    if (p.shaders != kShaders) continue;  // the card does not offer it
    REXLOG_INFO("[update] downloading {} ({} bytes)", p.version, p.bytes);
    error.clear();
    if (Update(p, error)) {
      g_phase.store(Phase::kReady, std::memory_order_release);
      return;
    }
    const bool cancelled = g_cancel.load(std::memory_order_relaxed);
    REXLOG_INFO("[update] {}: {}", cancelled ? "cancelled" : "failed", error);
    g_phase.store(cancelled ? Phase::kAvailable : Phase::kFailed, std::memory_order_release);
  }
}
#endif  // NFSCARBON_UPDATER

void Skip(const std::string& version) {  // "Don't notify me about this version", kept in the toml too
  g_skipped.store(true, std::memory_order_relaxed);
  rex::cvar::SetFlagByName("update_skip", version);
  const bool ok = blur::GameMenuWriteKey(g_config, "update_skip", "\"" + version + "\"");
  REXLOG_INFO("[update] no notice about {}{}", version, ok ? "" : " (the toml cannot be written)");
}

void RequestDownload() {
  g_cancel.store(false, std::memory_order_relaxed);
  g_downloaded.store(0, std::memory_order_relaxed);
  g_phase.store(Phase::kDownloading, std::memory_order_release);
  {
    std::lock_guard<std::mutex> l(g_mutex);
    g_requested = true;
  }
  g_changed.notify_one();
}

// ---- The window ----
class Dialog final : public DialogBox {
 public:
  Dialog(rex::ui::ImGuiDrawer* d, std::function<int()> language, std::function<void()> close_game)
      : DialogBox(d, std::move(language)), close_game_(std::move(close_game)) {}

  bool WantsFrame() const override { return open_ || g_open.load(std::memory_order_relaxed) || NoticeShows(); }

 protected:
  void OnDraw(ImGuiIO& io) override {
    if (g_open.exchange(false, std::memory_order_acq_rel) && !open_ &&
        g_phase.load(std::memory_order_acquire) != Phase::kNothing && !rex::ui::GameInputBlocked()) {
      open_ = true;
      closing_ = released_ = false;
      rex::ui::SetGameInputBlocked(true);
      REXLOG_INFO("[update] card open");
    }
    if (!open_) {
      if (NoticeShows()) Notice(io);
      return;
    }
    rex::ui::NoteGameInputBlockDrawn();
    if (closing_) {  // the game gets the controller back when no button is held
      if (!AnyButtonDown()) {
        rex::ui::SetGameInputBlocked(false);
        open_ = closing_ = false;
      }
      return;
    }
    if (!released_ && !AnyButtonDown()) released_ = true;
    Card(io);
  }

 private:
  static constexpr double kNoticeSeconds = 20.0;

  bool NoticeShows() const {
    return !notice_seen_ && !open_ && g_phase.load(std::memory_order_acquire) == Phase::kAvailable &&
           !g_skipped.load(std::memory_order_relaxed) && !rex::ui::GameInputBlocked();
  }

  const char* T(int i) const { return kTexts[i][row_]; }

  void Notice(ImGuiIO& io) {
    const double now = ImGui::GetTime();
    if (notice_from_ < 0) {
      notice_from_ = now;
      REXLOG_INFO("[update] notice on screen");
    }
    if (now - notice_from_ > kNoticeSeconds) {
      notice_seen_ = true;
      return;
    }
    std::string version;
    {
      std::lock_guard<std::mutex> l(g_mutex);
      version = g_release.version;
    }
    const float m = io.DisplaySize.y * 0.04f;
    if (BeginBox(io, "##version_notice", ImVec2(io.DisplaySize.x - m, m), ImVec2(1, 0), 0)) {
      ImGui::PushStyleColor(ImGuiCol_Text, style_.accent);
      ImGui::TextUnformatted(With(T(T_AVAILABLE), version.c_str()).c_str());
      ImGui::PopStyleColor();
      ImGui::TextUnformatted(With(T(T_YOURS), NFSCARBON_VERSION).c_str());
      Gap(0.2f);
      ImGui::TextUnformatted(T(T_PRESS));
    }
    EndBox();
  }

  // The news in the menu's language, or in English if there are none or the font lacks a character.
  const std::vector<std::string>& News(const Release& p) const {
    const auto& n = p.news[row_];
    if (row_ == 0 || n.empty()) return p.news[0];
    ImFontBaked* font = ImGui::GetFontBaked();
    for (const std::string& l : n) {
      for (const char* s = l.c_str(); *s;) {
        const unsigned char c = static_cast<unsigned char>(*s);
        const int k = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        unsigned u = k == 1 ? c : c & (0xFFu >> (k + 1));
        for (int i = 1; i < k; ++i) {
          if (!s[i]) return p.news[0];
          u = (u << 6) | (static_cast<unsigned char>(s[i]) & 0x3Fu);
        }
        if (u > 0xFFFF || !font->FindGlyphNoFallback(ImWchar(u))) return p.news[0];
        s += k;
      }
    }
    return n;
  }

  void Card(ImGuiIO& io) {
    const Phase phase = g_phase.load(std::memory_order_acquire);
    if (phase != phase_seen_) {
      phase_seen_ = phase;
      released_ = false;  // one screen's button is not valid for the next
      std::lock_guard<std::mutex> l(g_mutex);
      p_ = g_release;
    }
    const Release& p = p_;
    // Accept and back follow the layout, as in the menu: by letter A accepts; with the Xbox layout, by position, B does.
    const bool by_letter = io.ConfigNavSwapGamepadButtons;
    const ImGuiKey yes = by_letter ? ImGuiKey_GamepadFaceRight : ImGuiKey_GamepadFaceDown;
    const ImGuiKey no = by_letter ? ImGuiKey_GamepadFaceDown : ImGuiKey_GamepadFaceRight;
    const char* const yes_letter = by_letter ? "A" : "B";
    const char* const no_letter = by_letter ? "B" : "A";
    bool leave = false;
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(0, 0, 0, 110));
    if (BeginBox(io, "##version_card", ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImVec2(0.5f, 0.5f),
                 0.64f)) {
      if (phase == Phase::kAvailable) {
        const bool by_page = p.shaders != kShaders;
        Title(With(T(T_AVAILABLE), p.version.c_str()));
        Small(With(T(T_YOURS), NFSCARBON_VERSION), true);
        const auto& n = News(p);
        if (!n.empty()) {
          Gap(0.2f);
          ImGui::TextUnformatted(T(T_NEWS));
          for (const std::string& l : n) Small("- " + l, false);
        }
        Gap(0.2f);
        if (by_page) {
          ImGui::TextWrapped("%s", With(T(T_WEB), kWeb).c_str());
        } else {
          Small(With(T(T_DOWNLOAD), int((p.bytes + (1 << 20) - 1) >> 20)), true);
        }
        std::vector<Button> buttons = {{"X", ImGuiKey_GamepadFaceUp, ImGuiKey_X, T(T_SKIP), false},
                                       {no_letter, no, ImGuiKey_Escape, T(by_page ? T_BACK : T_NOT_NOW), by_page}};
        if (!by_page) buttons.push_back({yes_letter, yes, ImGuiKey_Enter, T(T_UPDATE), true});
        switch (Buttons(buttons)) {
          case 0:
            Skip(p.version);
            leave = true;
            break;
          case 1:
            leave = true;
            break;
          case 2:
            RequestDownload();
            break;
        }
      } else if (phase == Phase::kDownloading) {
        Title(With(T(T_DOWNLOADING), p.version.c_str()));
        const uint64_t done = std::min(g_downloaded.load(std::memory_order_relaxed), p.bytes);
        const float part = p.bytes ? float(double(done) / double(p.bytes)) : 0.0f;
        Gap(0.3f);
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, style_.accent);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, style_.accent_dark);
        ImGui::ProgressBar(part, ImVec2(-1.0f, style_.font_size * 0.5f), "");
        ImGui::PopStyleColor(2);
        char t[64];
        std::snprintf(t, sizeof(t), "%d / %d MB (%d %%)", int(done >> 20), int((p.bytes + (1 << 20) - 1) >> 20),
                      int(part * 100.0f));
        Small(t, false);
        if (Buttons({{no_letter, no, ImGuiKey_Escape, T(T_CANCEL), false}}) == 0)
          g_cancel.store(true, std::memory_order_relaxed);
      } else if (phase == Phase::kReady) {
        Title(With(T(T_READY), p.version.c_str()));
        ImGui::TextWrapped("%s", T(T_REOPEN));
        switch (Buttons({{no_letter, no, ImGuiKey_Escape, T(T_KEEP_PLAYING), false},
                         {yes_letter, yes, ImGuiKey_Enter, T(T_CLOSE_GAME), true}})) {
          case 0:
            leave = true;
            break;
          case 1:
            REXLOG_INFO("[update] close the game");
            leave = true;
            if (close_game_) close_game_();
            break;
        }
      } else {
        Title(T(T_FAILED));
        ImGui::TextWrapped("%s", T(T_FAILED_HELP));
        switch (Buttons({{no_letter, no, ImGuiKey_Escape, T(T_BACK), false},
                         {yes_letter, yes, ImGuiKey_Enter, T(T_RETRY), true}})) {
          case 0:
            leave = true;
            break;
          case 1:
            RequestDownload();
            break;
        }
      }
    }
    EndBox();
    if (leave) closing_ = notice_seen_ = true;
  }

  std::function<void()> close_game_;
  Release p_;
  bool notice_seen_ = false;
  double notice_from_ = -1;
  Phase phase_seen_ = Phase::kNothing;
};

}  // namespace

std::string Texts() {
  std::string s;
  for (const auto& t : kTexts)
    for (const char* x : t) s += x;
  return s;
}

}  // namespace nfscarbon::update

extern void (*rex_switch_update_combo)();  // sdk/src/input/switch/switch_input_driver.cpp

namespace nfscarbon::update {

rex::ui::ImGuiDialog* CreateDialog(rex::ui::ImGuiDrawer* drawer, fs::path config, std::function<int()> language,
                                   std::function<void()> close_game) {
  g_config = std::move(config);
#if NFSCARBON_UPDATER
  if (REXCVAR_GET(update_check) && !g_thread.joinable()) {
    rex_switch_update_combo = [] {
      if (g_phase.load(std::memory_order_acquire) != Phase::kNothing) g_open.store(true, std::memory_order_release);
    };
    g_thread = std::thread(ThreadMain);
  }
#endif
  return new Dialog(drawer, std::move(language), std::move(close_game));
}

}  // namespace nfscarbon::update
