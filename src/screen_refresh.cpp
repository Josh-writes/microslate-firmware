#include "screen_refresh.h"

#include <Arduino.h>
#include <HalDisplay.h>
#include <Preferences.h>

#include <cstdio>

extern bool screenDirty;   // main.cpp
extern uint8_t editorCursorStyle;   // main.cpp: 0 Block, 1 Thin bar, 2 Cell block

namespace refresh {
namespace {

constexpr uint32_t kPowerHoldMs = 10000;   // the panel stays powered this long after the last refresh (longer is not advised)
constexpr uint32_t kHeaderHoldMs = 1500;   // a held header catches up after this long without a key
constexpr uint32_t kCleanIdleMs = 2000;    // an automatic clean waits for this much quiet
constexpr uint16_t kCleanEvery = 250;      // Fast: one full clean after this many quick frames (it ghosts a little)

uint8_t g_level = 0;      // 0 Clean; 1 Fast (tuned glass) or Fast 1..3 (beta glass)
bool g_beta = false;
uint8_t g_betaFrames[4] = {};   // beta: Fast level -> frames
uint8_t g_cursor[2] = {1, 2};   // cursor style for Clean, for Fast: thin bar, cell block
bool g_quick = false;
bool g_wasWriting = false;   // the last frame was the note with nothing over it
int8_t g_applied = -1;       // the waveform the panel is set to: 1 Fast, 0 Clear, -1 not set yet
bool g_cleanRequested = false;
bool g_headerHeld = false;
uint16_t g_keys = 0;      // applied key presses the next editor frame carries
uint16_t g_frames = 0;    // quick frames since the last clean
uint32_t g_noteUntilMs = 0;   // Ctrl+E's header note shows until then
bool g_noteShown = false;

// Fast only for a typing frame that follows another: a menu, and the first frame after it closes, use Clear so no
// trace of the menu stays.
uint8_t maxLevel() { return g_beta ? 3 : 1; }

void apply(bool fastFrame) {
  if (!display.supportsQuickRefresh()) return;
  g_quick = true;
  const int8_t want = g_level && fastFrame ? static_cast<int8_t>(g_level) : 0;
  if (want == g_applied) return;
  g_applied = want;
  if (want && g_beta) display.setQuickFrames(g_betaFrames[want]);
  display.setQuickRefresh(want ? freeink::QuickRefresh::Fast : freeink::QuickRefresh::Clear);
}

void save() {
  Preferences p;
  p.begin("refresh", false);
  p.putUChar("level", g_level);
  p.end();
}

void setLevel(uint8_t level) {
  g_level = level;
  applyCursor();
  g_frames = 0;
  g_applied = -1;   // beta levels change the frame count: set it again with the next frame
  apply(false);     // the menu is open: the next typing frame picks Fast up (beforeDraw)
  save();
}

}  // namespace

bool present() { return display.supportsQuickRefresh(); }

void applyCursor() {
  if (present()) editorCursorStyle = g_cursor[g_level ? 1 : 0];
}

void cursorChanged() {
  if (!present()) return;
  g_cursor[g_level ? 1 : 0] = editorCursorStyle < 3 ? editorCursorStyle : 0;
  Preferences p;
  p.begin("refresh", false);
  p.putUChar(g_level ? "curF" : "curC", g_cursor[g_level ? 1 : 0]);
  p.end();
}

bool beta() { return g_beta; }

void begin() {
  if (present()) {
#if defined(MS_REFRESH_BETA_PREVIEW)
    // Test builds: a tuned panel acts as untuned glass so the beta choice can be checked on our own devices. Its
    // levels are spread around the tuned Fast count.
    const uint8_t f = display.quickFrames();
    g_beta = f > 0;
    g_betaFrames[1] = static_cast<uint8_t>(f + (f + 1) / 2);
    g_betaFrames[2] = f;
    g_betaFrames[3] = static_cast<uint8_t>(f > 3 ? f - f / 3 : f);
#elif defined(MS_QUICK_TUNING)
    g_beta = false;   // a panel being tuned: Clean / Fast, the tuning keys set the waveform (beta levels would reset it)
#else
    g_beta = !display.quickRefreshTuned();
    for (uint8_t l = 1; l <= 3; ++l) g_betaFrames[l] = display.quickBetaFrames(l);
#endif
    if (g_beta && !(g_betaFrames[1] && g_betaFrames[2] && g_betaFrames[3])) g_beta = false;   // no levels: Fast as tuned
  }
  Preferences p;
  p.begin("refresh", true);
  const uint8_t legacy = p.getBool("fast", false) ? 1 : 0;   // 3.0.6 test builds kept a bool
  g_level = p.getUChar("level", legacy);
  g_cursor[0] = p.getUChar("curC", g_cursor[0]);
  g_cursor[1] = p.getUChar("curF", g_cursor[1]);
  p.end();
  if (g_cursor[0] > 2) g_cursor[0] = 1;
  if (g_cursor[1] > 2) g_cursor[1] = 2;
  if (g_level > maxLevel()) g_level = maxLevel();
  apply(false);
}

void cycle(int dir) {
  const uint8_t n = maxLevel() + 1;   // Clean plus the Fast levels
  setLevel(static_cast<uint8_t>((g_level + (dir < 0 ? n - 1 : 1)) % n));
}

const char* label() {
  if (!present()) return "";
  if (!g_level) return "Clean";
  if (!g_beta) return "Fast";
  static const char* const kBeta[] = {"", "Fast 1 (beta)", "Fast 2 (beta)", "Fast 3 (beta)"};
  return kBeta[g_level];
}

void toggle() {
  if (!present()) return;
  cycle(1);
  g_noteUntilMs = millis() + 2500;
  g_noteShown = true;
}

const char* headerNote() {
  if (!g_noteShown || (int32_t)(g_noteUntilMs - millis()) <= 0) return nullptr;
  static char note[32];
  snprintf(note, sizeof(note), "Refresh: %s", label());
  return note;
}

bool noteExpired() {
  if (!g_noteShown || (int32_t)(g_noteUntilMs - millis()) > 0) return false;
  g_noteShown = false;
  return true;
}

void beforeDraw(bool writing) {
  apply(writing && g_wasWriting);
  g_wasWriting = writing;
}

bool quick() { return g_quick; }

void requestClean() { g_cleanRequested = true; }

void noteKey() {
  if (g_keys < 0xFFFF) g_keys++;
}

bool holdHeaderForTyping() {
  const bool keys = g_keys > 0;
  g_keys = 0;
  g_headerHeld = g_quick && keys;
  return g_headerHeld;
}

void frameSent() {
  if (g_quick && g_frames < 0xFFFF) g_frames++;
}

void loop(bool busy) {
  static uint32_t lastBusyMs = 0;
  static bool powerOffDue = false;
  if (busy) {
    lastBusyMs = millis();
    powerOffDue = g_quick;
    return;
  }
  const uint32_t idle = millis() - lastBusyMs;
  if (g_headerHeld && idle >= kHeaderHoldMs) {
    g_headerHeld = false;   // typing paused: the header catches up
    screenDirty = true;
  } else if (g_cleanRequested || (g_quick && g_level && g_frames >= kCleanEvery && idle >= kCleanIdleMs)) {
    g_cleanRequested = false;
    g_frames = 0;
    display.displayBuffer(HalDisplay::HALF_REFRESH);
    lastBusyMs = millis();
    powerOffDue = g_quick;
  } else if (powerOffDue && idle >= kPowerHoldMs) {
    powerOffDue = false;
    display.powerOffIdle();
  }
}

}  // namespace refresh
