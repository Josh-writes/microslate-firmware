#include "transfer_service.h"

#include "transfer_page.h"
#include <GfxRenderer.h>
#include "sleep_page.h"
#include "../sleep/sleep_rules.h"
#include "../sleep/sleep_screen.h"
#include "transfer_rules.h"
#include "../file_manager.h"
#include "../wifi_sync.h"
#include "../update/update_notice.h"
#include "../settings_menu.h"
#include "../sync/cloud_service.h"
#include "../diag/mem_diag.h"
#include "../ble_keyboard.h"
#include "../key_latency.h"
#include "../update/fw_update.h"

#include <Arduino.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <SDCardManager.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#if !defined(RELEASE_BUILD)
#include <esp_ota_ops.h>
#include <esp_task_wdt.h>
#endif

#include <cstring>
#include <string>

extern bool screenDirty;
extern UIState currentState;
extern int selectedFileIndex;
extern int settingsTab;
extern int settingsSelection;
extern bool settingsForgetPending;
extern GfxRenderer renderer;
void registerActivity();

namespace transfer {
namespace {

constexpr const char* kHostName = "microslate";

struct Entry {
  char file[MAX_FILENAME_LEN];
  char title[MAX_TITLE_LEN];
};

Phase g_phase = Phase::Off;
bool g_hotspot = false;
UIState g_backTo = UIState::MAIN_MENU;
bool g_one = false;
bool g_picture = false;   // openPicture(): the page takes a sleep picture
FsFile g_up;              // picture being received
size_t g_upLen = 0;
bool g_upBad = false;
Entry* g_list = nullptr;   // what is on offer, fixed when the screen opens so list positions never move
int g_count = 0;
std::string g_code, g_pass, g_ssid;
char g_what[MAX_TITLE_LEN + 4] = "";
char g_ip[16] = "";
const char* g_error = "";
int g_sent = 0;
WebServer* g_server = nullptr;
DNSServer* g_dns = nullptr;
View g_view;

// X4, X3: the hotspot runs after a restart without Bluetooth (about 60 KB more). Next to the keyboard a phone's
// traffic left it under 2 KB and pages stalled (2026-12-01). What the screen shares is kept across the restart.
struct HotspotBoot {
  uint32_t magic;
  uint8_t backTo;
  bool one, picture;
  char file[MAX_FILENAME_LEN];
};
constexpr uint32_t kHotspotMagic = 0x4d534850;   // "MSHP"
RTC_NOINIT_ATTR HotspotBoot g_hotspotBoot;
bool g_restartWanted = false;
UIState g_restartTo = UIState::MAIN_MENU;

uint32_t rnd() { return esp_random(); }

// The access code and the hotspot password stay the same on this device, so a bookmark keeps working and a phone that
// joined the hotspot once joins again by itself.
void loadSecrets() {
  Preferences p;
  if (!p.begin("transfer", false)) {
    g_code = makeCode(kCodeLen, rnd);
    g_pass = makeCode(kHotspotPassLen, rnd);
    return;
  }
  g_code = p.getString("code", "").c_str();
  g_pass = p.getString("appass", "").c_str();
  if (!codeLooksValid(g_code, kCodeLen)) { g_code = makeCode(kCodeLen, rnd); p.putString("code", g_code.c_str()); }
  if (!codeLooksValid(g_pass, kHotspotPassLen)) { g_pass = makeCode(kHotspotPassLen, rnd); p.putString("appass", g_pass.c_str()); }
  p.end();
}

void snapshot(const char* noteFile) {
  delete[] g_list;
  g_count = 0;
  FileInfo* files = getFileList();
  const int fc = getFileCount();
  g_list = new Entry[g_one ? 1 : (fc > 0 ? fc : 1)];
  if (g_one) {
    snprintf(g_list[0].file, sizeof(g_list[0].file), "%s", noteFile);
    snprintf(g_list[0].title, sizeof(g_list[0].title), "%s", noteFile);
    for (int i = 0; i < fc; i++)
      if (strcmp(files[i].filename, noteFile) == 0) snprintf(g_list[0].title, sizeof(g_list[0].title), "%s", files[i].title);
    g_count = 1;
    snprintf(g_what, sizeof(g_what), "%s", g_list[0].title);
    return;
  }
  for (int i = 0; i < fc; i++) {
    snprintf(g_list[i].file, sizeof(g_list[i].file), "%s", files[i].filename);
    snprintf(g_list[i].title, sizeof(g_list[i].title), "%s", files[i].title);
  }
  g_count = fc;
  snprintf(g_what, sizeof(g_what), "All notes");
}

void notePath(int i, char* out, size_t n) { snprintf(out, n, "/notes/%s", g_list[i].file); }

void sendPlain(int status, const char* text) {
  g_server->sendHeader("Cache-Control", "no-store");
  g_server->send(status, "text/plain; charset=utf-8", text);
}

void redirectToPage() {
  std::string to = std::string("http://") + g_ip + "/" + g_code + "/";
  g_server->sendHeader("Location", to.c_str(), true);
  g_server->sendHeader("Cache-Control", "no-store");
  g_server->send(302, "text/plain", "");
}

void sendList() {
  std::string j = std::string("{\"mode\":\"") + (g_one ? "one" : "all") + "\",\"notes\":[";
  char path[MAX_FILENAME_LEN + 8];
  for (int i = 0; i < g_count; i++) {
    notePath(i, path, sizeof(path));
    auto f = SdMan.open(path, O_RDONLY);
    if (!f) continue;   // gone since the screen opened
    const unsigned long size = (unsigned long)f.size();
    f.close();
    if (j.back() == '}') j += ',';
    j += "{\"i\":" + std::to_string(i) + ",\"name\":" + jsonString(g_list[i].file) + ",\"title\":" +
         jsonString(g_list[i].title) + ",\"size\":" + std::to_string(size) + "}";
  }
  j += "]}";
  g_server->sendHeader("Cache-Control", "no-store");
  g_server->send(200, "application/json", j.c_str());
}

// Picture mode: the page asks for the screen size to make the picture for.
void sendPictureInfo() {
  char j[64];
  snprintf(j, sizeof(j), "{\"mode\":\"picture\",\"w\":%d,\"h\":%d}", renderer.getScreenWidth(),
           renderer.getScreenHeight());
  g_server->sendHeader("Cache-Control", "no-store");
  g_server->send(200, "application/json", j);
}

void sendJson(int status, const std::string& j) {
  g_server->sendHeader("Cache-Control", "no-store");
  g_server->send(status, "application/json", j.c_str());
}

// The picture arrives in pieces (multipart form): straight to a temporary file, at most kMaxPictureBytes.
void pictureChunk() {
  registerActivity();
  HTTPUpload& u = g_server->upload();
  if (u.status == UPLOAD_FILE_START) {
    if (g_up) g_up.close();
    if (!SdMan.exists("/sleep")) SdMan.mkdir("/sleep");
    SdMan.remove(sleepscr::kUploadTmp);
    g_up = SdMan.open(sleepscr::kUploadTmp, O_WRONLY | O_CREAT | O_TRUNC);
    g_upLen = 0;
    g_upBad = !g_up;
  } else if (u.status == UPLOAD_FILE_WRITE) {
    if (g_upBad) return;
    g_upLen += u.currentSize;
    if (g_upLen > sleepscr::kMaxPictureBytes || g_up.write(u.buf, u.currentSize) != u.currentSize) g_upBad = true;
  } else if (u.status == UPLOAD_FILE_END) {
    if (g_up) g_up.close();
  } else if (u.status == UPLOAD_FILE_ABORTED) {
    if (g_up) g_up.close();
    g_upBad = true;
  }
}

void pictureDone() {
  registerActivity();
  if (g_up) g_up.close();
  std::string name;
  const char* err = "";
  if (g_upBad || g_upLen == 0) {
    SdMan.remove(sleepscr::kUploadTmp);
    sendJson(400, std::string("{\"error\":") +
                      jsonString(g_upLen > sleepscr::kMaxPictureBytes ? "That picture is too large."
                                                                      : "The MicroSlate could not store the picture.") +
                      "}");
    return;
  }
  if (!sleepscr::acceptUpload(name, err)) {
    sendJson(400, std::string("{\"error\":") + jsonString(err) + "}");
    return;
  }
  g_sent++;
  screenDirty = true;
  sendJson(200, std::string("{\"ok\":true,\"label\":") + jsonString(sleepscr::pictureLabel(name)) + "}");
}

void sendNote(int i) {
  if (i < 0 || i >= g_count) { sendPlain(404, "That note is not shared."); return; }
  char path[MAX_FILENAME_LEN + 8];
  notePath(i, path, sizeof(path));
  auto f = SdMan.open(path, O_RDONLY);
  if (!f) { sendPlain(404, "That note is not on the MicroSlate any more."); return; }
  const bool dl = g_server->hasArg("dl");
  g_server->sendHeader("Cache-Control", "no-store");
  if (dl) g_server->sendHeader("Content-Disposition", contentDisposition(g_list[i].file).c_str());
  g_server->setContentLength(f.size());
  g_server->send(200, "text/plain; charset=utf-8", "");
  uint8_t buf[1024];
  WiFiClient client = g_server->client();
  bool ok = true;
  while (ok && f.available()) {
    const int n = f.read(buf, sizeof(buf));
    if (n <= 0) break;
    ok = client.write(buf, n) == (size_t)n;
    registerActivity();
  }
  f.close();
  if (ok && !g_server->hasArg("p")) {   // ?p=1: the list page fetching ahead for its Copy buttons, not a send
    g_sent++;
    screenDirty = true;
  }
  DBG_PRINTF("[XFER] sent %s%s%s\n", g_list[i].file, dl ? " (download)" : "", ok ? "" : " (stopped)");
}

// Wrong codes on a shared network: after kWrongCodesMax in a row, every code is refused for kCodeLockMs, so a script
// cannot try the 4-character codes in a few hours. The right code resets the count. (On the hotspot, whoever joined
// with its password is sent to the page anyway.)
constexpr int kWrongCodesMax = 5;
constexpr uint32_t kCodeLockMs = 30000;
int g_wrongCodes = 0;
uint32_t g_codeLockUntil = 0;

// "/abcd..." where abcd has the length of a code: a guess at the code (not /favicon.ico and the like).
bool codeAttempt(const std::string& path) {
  if (path.size() < 1 + (size_t)kCodeLen || path[0] != '/') return false;
  const size_t end = path.find('/', 1);
  return (end == std::string::npos ? path.size() : end) - 1 == (size_t)kCodeLen;
}

void handleRequest() {
  registerActivity();   // the device sleeps on no activity as usual; a page in use counts as activity
  const std::string path = g_server->uri().c_str();
  const Request r = parse(path, g_code);
  if (!g_hotspot) {
    if (g_codeLockUntil && (int32_t)(millis() - g_codeLockUntil) < 0) {
      sendPlain(429, "MicroSlate: too many wrong codes. Wait half a minute, then try again.");
      return;
    }
    g_codeLockUntil = 0;
    if (r.route != Route::Unknown) {
      g_wrongCodes = 0;
    } else if (codeAttempt(path) && ++g_wrongCodes >= kWrongCodesMax) {
      DBG_PRINTLN("[XFER] too many wrong codes: refusing codes for 30 s");
      g_wrongCodes = 0;
      g_codeLockUntil = (millis() + kCodeLockMs) | 1;
    }
  }
  switch (r.route) {
    case Route::Page:
      g_server->sendHeader("Cache-Control", "no-store");
      if (g_picture) g_server->send_P(200, "text/html; charset=utf-8", kSleepPage, sizeof(kSleepPage) - 1);
      else g_server->send_P(200, "text/html; charset=utf-8", kTransferPage, sizeof(kTransferPage) - 1);
      return;
    case Route::List: if (g_picture) sendPictureInfo(); else sendList(); return;
    case Route::Note: if (g_picture) break; sendNote(r.index); return;
    case Route::NoCode: redirectToPage(); return;
    case Route::Unknown: break;
  }
  // On the hotspot every address leads to the page: that is what makes a phone pop it up by itself after joining.
  if (g_hotspot) { redirectToPage(); return; }
  sendPlain(404, "MicroSlate: add the code shown on the Transfer screen to the address, for example microslate.local/abcd");
}

#if defined(MS_KEY_LATENCY)
// Test builds only (key_latency.h, Ctrl+Alt+U): http://microslate.local/latency.log is the [LAT] log, no code needed;
// ?clear=1 empties it once the PC has its copy.
void sendLatencyLog() {
  registerActivity();
  if (g_server->hasArg("clear")) {
    auto c = SdMan.open(keylat::kLatencyLog, O_WRONLY | O_CREAT | O_TRUNC);
    if (c) c.close();
    sendPlain(200, "cleared\n");
    return;
  }
  auto f = SdMan.open(keylat::kLatencyLog, O_RDONLY);
  if (!f) { sendPlain(404, "no latency.log yet\n"); return; }
  g_server->sendHeader("Cache-Control", "no-store");
  g_server->setContentLength(f.size());
  g_server->send(200, "text/plain; charset=utf-8", "");
  uint8_t buf[1024];
  WiFiClient client = g_server->client();
  while (f.available()) {
    const int n = f.read(buf, sizeof(buf));
    if (n <= 0 || client.write(buf, n) != (size_t)n) break;
  }
  f.close();
}
#endif

#if !defined(RELEASE_BUILD)
// Wi-Fi install, test and debug builds only (never RELEASE_BUILD): with the Transfer screen open, the PC sends a
// firmware image to POST /<code>/firmware?device=<x4pro|sticky|e1001|x4c> (multipart field "file"; script:
// MicroSlate-workspace/scripts/wifi-install.ps1). Same checks as Firmware update: the device name must match, the image
// must start with this chip's header, esp_ota_end verifies it; then it goes into the other app slot and the device
// restarts on it. A failed or interrupted send leaves the running firmware as it was. It replaces a reader in the
// other slot without the automatic reader download that Firmware update sets up.
esp_ota_handle_t g_ota = 0;
bool g_otaOpen = false;
const char* g_otaErr = nullptr;
size_t g_otaLen = 0;
uint32_t g_restartAt = 0;

void firmwareChunk() {
  registerActivity();
  // The whole upload (3-4 MB, ~30-60 s) runs inside one handleClient(): without this the loop task's 30 s watchdog
  // restarts the device mid-install (seen 2026-12-12).
  esp_task_wdt_reset();
  HTTPUpload& u = g_server->upload();
  if (u.status == UPLOAD_FILE_START) {
    if (g_otaOpen) esp_ota_abort(g_ota);
    g_otaOpen = false;
    g_otaLen = 0;
    g_otaErr = nullptr;
    if (!g_server->hasArg("device") || g_server->arg("device") != fwupdate::device() || !fwupdate::device()[0]) {
      g_otaErr = "wrong device";
      return;
    }
    const esp_partition_t* slot = esp_ota_get_next_update_partition(nullptr);
    if (!slot || esp_ota_begin(slot, OTA_WITH_SEQUENTIAL_WRITES, &g_ota) != ESP_OK) { g_otaErr = "no update slot"; return; }
    g_otaOpen = true;
    // Unlike Firmware update, no automatic reader download afterwards (Josh, 2026-12-12): a reader in this slot is
    // simply gone; Settings > Wi-Fi > Reader offers it again when wanted.
    DBG_PRINTF("[XFER] firmware: receiving into %s\n", slot->label);
  } else if (u.status == UPLOAD_FILE_WRITE) {
    if (!g_otaOpen || g_otaErr) return;
    if (g_otaLen == 0) {
      uint8_t hdr[16];
      const esp_partition_t* running = esp_ota_get_running_partition();
      if (u.currentSize < 16 || !running || esp_partition_read(running, 0, hdr, sizeof(hdr)) != ESP_OK ||
          u.buf[0] != 0xE9 || memcmp(u.buf + 12, hdr + 12, 2) != 0) {
        g_otaErr = "not a firmware image for this chip";
        return;
      }
    }
    if (esp_ota_write(g_ota, u.buf, u.currentSize) != ESP_OK) { g_otaErr = "write failed"; return; }
    if ((g_otaLen + u.currentSize) / (512 * 1024) != g_otaLen / (512 * 1024))
      DBG_PRINTF("[XFER] firmware: %u KB\n", (unsigned)((g_otaLen + u.currentSize) / 1024));
    g_otaLen += u.currentSize;
  } else if (u.status == UPLOAD_FILE_END) {
    if (!g_otaOpen || g_otaErr) return;
    g_otaOpen = false;
    if (esp_ota_end(g_ota) != ESP_OK) { g_otaErr = "image check failed"; return; }
    const esp_partition_t* slot = esp_ota_get_next_update_partition(nullptr);
    if (!slot || esp_ota_set_boot_partition(slot) != ESP_OK) g_otaErr = "could not switch slots";
  } else if (u.status == UPLOAD_FILE_ABORTED) {
    g_otaErr = "upload stopped";
  }
}

void firmwareDone() {
  registerActivity();
  if (g_otaOpen) { esp_ota_abort(g_ota); g_otaOpen = false; if (!g_otaErr) g_otaErr = "incomplete"; }
  if (g_otaErr || g_otaLen == 0) {
    DBG_PRINTF("[XFER] firmware refused: %s\n", g_otaErr ? g_otaErr : "empty");
    sendPlain(400, (std::string("not installed: ") + (g_otaErr ? g_otaErr : "empty") + "\n").c_str());
    return;
  }
  DBG_PRINTF("[XFER] firmware installed, %u bytes: restarting\n", (unsigned)g_otaLen);
  sendPlain(200, (std::string("installed ") + std::to_string(g_otaLen) + " bytes, restarting\n").c_str());
  g_restartAt = (millis() + 1500) | 1;   // let the reply go out first
}
#endif

bool startServer() {
  g_server = new WebServer(80);
#if !defined(RELEASE_BUILD)
  g_server->on((std::string("/") + g_code + "/firmware").c_str(), HTTP_POST, firmwareDone, firmwareChunk);
#endif
#if defined(MS_KEY_LATENCY)
  g_server->on("/latency.log", HTTP_GET, sendLatencyLog);
#endif
  if (g_picture) g_server->on((std::string("/") + g_code + "/picture").c_str(), HTTP_POST, pictureDone, pictureChunk);
  g_server->onNotFound(handleRequest);
  g_server->begin();
  WiFi.setSleep(false);   // answer at once; only while the screen is open
  MDNS.end();
  // microslate.local only on a home network: on the hotspot the screen shows the address (and the phone opens the page
  // by itself where the hotspot answers every name). The name service needs a few KB the hotspot does not have on the
  // X4/X3.
  if (!g_hotspot && MDNS.begin(kHostName)) MDNS.addService("http", "tcp", 80);
  const IPAddress ip = g_hotspot ? WiFi.softAPIP() : WiFi.localIP();
  snprintf(g_ip, sizeof(g_ip), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
  if (!g_hotspot) g_ssid = WiFi.SSID().c_str();
  g_phase = Phase::Ready;
  screenDirty = true;
  memdiag::stage(g_hotspot ? "Transfer: hotspot page up" : "Transfer: page up");
  DBG_PRINTF("[XFER] serving %s at http://%s/%s/ on %s%s\n", g_what, g_ip, g_code.c_str(), g_ssid.c_str(),
             g_hotspot ? " (hotspot)" : " (microslate.local)");
  return true;
}

void stopServer() {
  if (g_server) {
    g_server->stop();
    delete g_server;
    g_server = nullptr;
  }
  if (g_dns) {
    g_dns->stop();
    delete g_dns;
    g_dns = nullptr;
  }
  MDNS.end();
}

// X4, X3 without room for Wi-Fi (wifiRadioReady): say so instead of starting it.
static bool noRoomForWifi() {
  if (wifiRadioReady()) return false;
  g_error = "Not enough memory for Wi-Fi";
  g_phase = Phase::Failed;
  screenDirty = true;
  return true;
}

void startHotspot() {
  if (noRoomForWifi()) return;
  stopServer();
  cloud::radioTakenOver();   // a sync in progress is stopped; it runs again later
  wifiSetHotspot(true);
  WiFi.disconnect(true);
  WiFi.mode(WIFI_AP);
  const uint64_t mac = ESP.getEfuseMac();
  char ssid[24];
  snprintf(ssid, sizeof(ssid), "MicroSlate-%02X%02X", (unsigned)((mac >> 32) & 0xFF), (unsigned)((mac >> 40) & 0xFF));
  g_ssid = ssid;
  // One phone at a time: every joined phone takes memory (the X4/X3 have little left with the hotspot up).
  if (!WiFi.softAP(ssid, g_pass.c_str(), 1, 0, 1)) {
    DBG_PRINTLN("[XFER] hotspot did not start");
    WiFi.mode(WIFI_OFF);
    wifiSetHotspot(false);   // else cloud sync and saved-network Wi-Fi stay blocked until a restart
    g_error = "The hotspot did not start";
    g_phase = Phase::Failed;
    screenDirty = true;
    return;
  }
  delay(100);
  g_hotspot = true;
  // Every name answered with the hotspot's address makes the phone pop the page up by itself, but it also sends all of
  // the phone's apps to the device at once. The X4/X3 run out of memory under that (2026-11-30: 16 KB free to 2 KB
  // within 30 s of a phone joining), so there the page is opened from its code or address instead.
  if (!kRadioShared) {
    g_dns = new DNSServer();
    g_dns->setErrorReplyCode(DNSReplyCode::NoError);
    g_dns->start(53, "*", WiFi.softAPIP());
  }
  startServer();
}

void beginLooking() {
  g_hotspot = false;
  g_error = "";
  if (WiFi.status() == WL_CONNECTED) { startServer(); return; }   // a recent sync left Wi-Fi up
  if (noRoomForWifi()) return;
  if (wifiQuickBegin()) { g_phase = Phase::Looking; screenDirty = true; return; }
  g_phase = Phase::NoWifi;   // no saved network at all
  screenDirty = true;
}

// "Start hotspot" / "Use hotspot". X4, X3 with the keyboard on: restart into the hotspot instead (loop() asks
// restartWanted()); the screen comes back the same, on the hotspot.
void hotspot() {
  if (!kRadioShared || blePaused()) { startHotspot(); return; }
  g_hotspotBoot.backTo = (uint8_t)g_backTo;
  g_hotspotBoot.one = g_one;
  g_hotspotBoot.picture = g_picture;
  snprintf(g_hotspotBoot.file, sizeof(g_hotspotBoot.file), "%s", g_one && g_list ? g_list[0].file : "");
  g_hotspotBoot.magic = kHotspotMagic;
  g_restartTo = UIState::TRANSFER;
  g_restartWanted = true;
}

void prepare(const char* noteFile, UIState backTo) {
  if (g_phase != Phase::Off) stop();
  g_backTo = backTo;
  g_one = noteFile && noteFile[0];
  g_picture = false;
  g_sent = 0;
  snapshot(noteFile);
  loadSecrets();
  g_wrongCodes = 0;
  g_codeLockUntil = 0;
  wifiHold(true);   // background sync must not switch Wi-Fi off under the page
  currentState = UIState::TRANSFER;
  DBG_PRINTF("[XFER] open: %s\n", g_what);
}

void preparePicture(UIState backTo) {
  if (g_phase != Phase::Off) stop();
  g_backTo = backTo;
  g_one = false;
  g_picture = true;
  g_sent = 0;
  delete[] g_list;
  g_list = nullptr;
  g_count = 0;
  snprintf(g_what, sizeof(g_what), "Sleep picture");
  loadSecrets();
  wifiHold(true);
  currentState = UIState::TRANSFER;
  DBG_PRINTLN("[XFER] open: sleep picture");
}

}  // namespace

void open(const char* noteFile, UIState backTo) {
  prepare(noteFile, backTo);
  beginLooking();
}

void openPicture(UIState backTo) {
  preparePicture(backTo);
  beginLooking();
}

bool restartWanted(UIState* screen) {
  if (!g_restartWanted) return false;
  *screen = g_restartTo;
  return true;
}

void resumeHotspot() {
  const HotspotBoot b = g_hotspotBoot;
  g_hotspotBoot.magic = 0;
  if (b.magic != kHotspotMagic) { currentState = UIState::MAIN_MENU; return; }
  if (b.picture) preparePicture((UIState)b.backTo);
  else prepare(b.one ? b.file : nullptr, (UIState)b.backTo);
  startHotspot();
}

void stop() {
  if (g_phase == Phase::Off) return;
  stopServer();
  if (g_up) g_up.close();
  if (g_hotspot) {
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);
    wifiSetHotspot(false);
  }
  g_hotspot = false;
  g_phase = Phase::Off;
  wifiHold(false);
  WiFi.setSleep(true);
  // A sync still running keeps Wi-Fi and switches it off when done; so does a Check for updates.
  if (!cloud::wifiInUse() && !updnotice::busy()) wifiQuickEnd();
  delete[] g_list;
  g_list = nullptr;
  g_count = 0;
  DBG_PRINTF("[XFER] closed after %d note(s) sent\n", g_sent);
}

void close() {
  if (blePaused()) {   // X4, X3 hotspot boot: a restart brings the keyboard back (loop() asks restartWanted())
    g_restartTo = wifiRadioRestartScreen(g_backTo);
    g_restartWanted = true;
    return;
  }
  const bool one = g_one;
  char file[MAX_FILENAME_LEN] = "";
  if (one && g_list) snprintf(file, sizeof(file), "%s", g_list[0].file);
  stop();
  currentState = g_backTo;
  if (g_backTo == UIState::SLEEP_PICTURES) sleepscr::refresh();
  if (g_backTo == UIState::FILE_BROWSER) {
    refreshFileList();
    // Back on the note that was shared (row 0 is "+ New note").
    FileInfo* files = getFileList();
    for (int i = 0; one && i < getFileCount(); i++)
      if (strcmp(files[i].filename, file) == 0) selectedFileIndex = i + 1;
  }
  screenDirty = true;
}

void loop() {
  if (g_phase == Phase::Off) return;
  if (currentState != UIState::TRANSFER) { stop(); return; }   // left by the power button or a home swipe
  switch (g_phase) {
    case Phase::Looking: {
#if !defined(RELEASE_BUILD)
      static unsigned long beat = 0;   // the loop is alive while it looks (the X4 scan stall, 2026-11-14)
      if (millis() - beat > 1000) {
        beat = millis();
        DBG_PRINTF("[XFER] looking: scan %d, status %d, %u bytes free\n", (int)WiFi.scanComplete(), (int)WiFi.status(),
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
      }
#endif
      const QuickWifi q = wifiQuickPoll();
      if (q == QuickWifi::Connected) startServer();
      else if (q == QuickWifi::Failed || q == QuickWifi::Idle) { g_phase = Phase::NoWifi; screenDirty = true; }
      break;
    }
    case Phase::Ready:
      if (g_dns) g_dns->processNextRequest();
      if (g_server) for (int i = 0; i < 8; i++) g_server->handleClient();
#if !defined(RELEASE_BUILD)
      if (g_restartAt && (int32_t)(millis() - g_restartAt) >= 0) {
        stopServer();
        Serial.flush();
        esp_restart();
      }
#endif
      if (!g_hotspot && WiFi.status() != WL_CONNECTED) {   // the network went away
        stopServer();
        DBG_PRINTLN("[XFER] Wi-Fi lost");
        g_phase = Phase::NoWifi;
        screenDirty = true;
      }
      break;
    default:
      break;
  }
}

// "No Wi-Fi": go and add the network (Settings, Wi-Fi tab, on "Add a network").
static void openWifiSettings() {
  stop();
  wifiSavedRefresh();
  settingsTab = kSettingsTabWifi;
  settingsSelection = wifiSavedCount() + 1;
  settingsForgetPending = false;
  currentState = UIState::SETTINGS;
  screenDirty = true;
}

void key(uint8_t k) {
  if (k == HID_KEY_ESCAPE) { close(); return; }
  // X4, X3 hotspot without the keyboard: leaving is all there is to do, so any button does it.
  if (blePaused() && g_phase == Phase::Ready && k) { close(); return; }
  if (g_phase == Phase::NoWifi && (k == HID_KEY_RIGHT || k == HID_KEY_DOWN)) { openWifiSettings(); return; }
  if (k != HID_KEY_ENTER) return;
  switch (g_phase) {
    case Phase::NoWifi: hotspot(); break;                 // Start hotspot
    case Phase::Ready: if (!g_hotspot) hotspot(); break;  // Use hotspot (guest and office networks often
                                                             // keep devices from reaching each other)
    case Phase::Failed: beginLooking(); break;            // Try again
    default: break;
  }
}

const View& view() {
  g_view.phase = g_phase;
  g_view.hotspot = g_hotspot;
  g_view.what = g_what;
  g_view.ssid = g_ssid.c_str();
  g_view.password = g_pass.c_str();
  g_view.code = g_code.c_str();
  snprintf(g_view.ip, sizeof(g_view.ip), "%s", g_ip);
  g_view.sent = g_sent;
  g_view.picture = g_picture;
  g_view.error = g_error;
  return g_view;
}

}  // namespace transfer
