#pragma once
// Key-to-ink timing log, in every build that is not a release (RELEASE_BUILD builds compile none of it). Stamps each
// key press at its arrival in the key queue (input_handler.cpp), then the editor frame that carries it: draw start,
// frame drawn, frame pushed to the panel, panel idle. One line per editor refresh:
//   [LAT] <controller> refresh=<Clean|Fast|-> inc=I dn=N keys=K wait=A draw=B push=C busy=D first=E last=F
// plus, on the X4 Pro UC8279 quick refresh: rows= span= setup= drf= sync= short=; on the E1001: wave=<p24|cp40|otp|full>
// box=WxH@Y setup= drf= sync= (the driver's last finished refresh); on the Stickies: wave=<q22|stock> hz= (the short
// waveform's frames and frame rate, or the vendor one).
// inc = the frame redrew only changed lines, dn = lines redrawn; keys = presses this refresh carries; wait = first
// arrival to draw start; draw = drawing the frame; push = sending it and starting the waveform; busy = waveform start
// to panel idle, seen by the main loop; first/last = arrival to idle for the oldest/newest key. All in ms. The log
// stops at the controller's busy line: the glyph's visible time needs the optical check.
// Every line goes to serial and to /microslate/latency.log on the SD card (kept in RAM, written after 3 s idle so the
// card never shares a typing refresh), each with millis() first. Lines that do not fit the 64 KB buffer are counted.
//
// Test keys, the same on every device (Ctrl+Alt, never passed on). Each one shows what it set in the note's header
// for 2.5 s and logs a [LAT] tune line; nothing is kept across a restart except the cursor (a real setting).
// The waveform keys ([ ] P F) only with -DMS_QUICK_TUNING (a panel being tuned); without it Fast and Clean are the
// driver's tested values, and Ctrl+E swaps them as in a release:
//   Ctrl+Alt+[ / ]  frames of the waveform Refresh is set to (Fast or Clean), one step down / up (about 40 ms of ink;
//                   panels with a tunable one: HalDisplay::quickFrames)
//   Ctrl+Alt+Shift+[ / ]  Clean's frames from either setting (menus use Clean on Fast too), down to the panel's own
//   Ctrl+Alt+P      Fast waveform shape (panels with a choice: the E1001's one or two phases)
//   Ctrl+Alt+F      Fast frame rate, next step (the E1001: 50, 70, 100, 130, 150, 200 Hz); the frame count follows so
//                   the ink time stays, and [ ] then step by about 40 ms of ink
//   Ctrl+Alt+0      one full clean refresh (as Ctrl+R)
//   Ctrl+Alt+U      save the note, write the log to the card and open Transfer (saved Wi-Fi). The PC reads
//                   http://microslate.local/latency.log (?clear=1 empties it), and a test build goes in through
//                   Transfer too: MicroSlate-workspace/scripts/wifi-install.ps1 and get-latency-log.ps1.

#if !defined(RELEASE_BUILD) && !defined(MS_KEY_LATENCY)
#define MS_KEY_LATENCY 1
#endif

#if defined(MS_KEY_LATENCY)
#include <Arduino.h>
#include <HalDisplay.h>
#include <SDCardManager.h>
#include <esp_heap_caps.h>
#include <cstdarg>

#include "driver/Uc8279X4Driver.h"
#if defined(FREEINK_DEVICE_E1001) && FREEINK_DEVICE_E1001
#include "driver/Uc8179E1001Driver.h"
#endif
#if defined(FREEINK_DEVICE_STICKY) && FREEINK_DEVICE_STICKY
#include "driver/Ssd1677Driver.h"
#include "driver/Ssd2677Driver.h"
#elif defined(FREEINK_DEVICE_X4) && FREEINK_DEVICE_X4
#include "driver/Ssd1677Driver.h"
#endif
#include "screen_refresh.h"

extern bool screenDirty;          // main.cpp

namespace keylat {

struct State {
  // Keys applied to the note and waiting for a frame (main loop only).
  uint32_t pendFirstUs = 0, pendLastUs = 0;
  uint16_t pendCount = 0;
  // The frame on its way to the panel.
  uint32_t firstUs = 0, lastUs = 0, drawUs = 0, drawnUs = 0, pushedUs = 0;
  uint16_t count = 0;
  bool inFlight = false;
  bool sendRequested = false;   // Ctrl+Alt+U: the main loop writes the log to the card and opens Transfer
  // What the last tuning key set, shown in the note's header until noteUntilMs (ui_renderer.cpp).
  char note[40] = "";
  uint32_t noteUntilMs = 0;
  bool noteChanged = false;     // the main loop redraws the note (shown or gone)
  // How the frame was drawn (ui_renderer.cpp, drawEditorChangedLines).
  uint16_t linesDrawn = 0;
  bool inc = false;
};

inline State& st() {
  static State s;
  return s;
}

// The SD copy of the lines.
struct Log {
  char* buf = nullptr;
  size_t len = 0;
  uint32_t dropped = 0;
};
constexpr size_t kLogSize = 64 * 1024;
constexpr const char* kLatencyLog = "/microslate/latency.log";

inline Log& lg() {
  static Log l;
  return l;
}

inline void logf(const char* fmt, ...) {
  char line[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof(line), fmt, ap);
  va_end(ap);
  Serial.print(line);
  Log& l = lg();
  if (l.buf == nullptr) l.buf = static_cast<char*>(heap_caps_malloc(kLogSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (l.buf == nullptr) return;
  const int n = snprintf(l.buf + l.len, kLogSize - l.len, "%lu %s", (unsigned long)millis(), line);
  if (n < 0 || l.len + n >= kLogSize) {
    l.dropped++;
    return;
  }
  l.len += n;
}

inline bool logPending() { return lg().len > 0 || lg().dropped > 0; }

// main loop, after 3 s with the panel idle: appends the buffered lines to the card.
inline void flushLog() {
  Log& l = lg();
  auto f = SdMan.open(kLatencyLog, O_WRONLY | O_CREAT | O_APPEND);
  if (f) {
    if (l.len) f.write(l.buf, l.len);
    if (l.dropped) f.printf("%lu [LAT] %lu lines dropped (buffer full)\n", (unsigned long)millis(), (unsigned long)l.dropped);
    f.close();
  }
  l.len = 0;
  l.dropped = 0;
}

// setup, after the display started: one line saying what is running.
inline void begin(const char* controller) {
  logf("[LAT] boot: %s, refresh %s, quick %s, fast frames %u, shape %s\n", controller ? controller : "?",
       refresh::present() ? refresh::label() : "-", refresh::quick() ? "on" : "off", (unsigned)display.quickFrames(),
       display.quickShape() ? display.quickShape() : "-");
}

inline void showNote(const char* fmt, ...) {
  State& s = st();
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(s.note, sizeof(s.note), fmt, ap);
  va_end(ap);
  s.noteUntilMs = millis() + 2500;
  s.noteChanged = true;
  logf("[LAT] tune: %s\n", s.note);
}

// The note's header text while a tuning note shows, else nullptr.
inline const char* noteText() {
  const State& s = st();
  return s.note[0] && (int32_t)(s.noteUntilMs - millis()) > 0 ? s.note : nullptr;
}

// processAllInput, before a key event is dispatched: true for a tuning key (not passed on).
inline bool onKeyEvent(uint8_t keyCode, uint8_t modifiers, bool pressed) {
  const bool ctrl = modifiers & 0x11, alt = modifiers & 0x44;
  if (!ctrl || !alt) return false;
  constexpr uint8_t kU = 0x18, k0 = 0x27, kP = 0x13, kF = 0x09, kOpen = 0x2F, kClose = 0x30, kW = 0x1A;
#if defined(MS_QUICK_TUNING)
  const bool waveKey = keyCode == kP || keyCode == kF || keyCode == kOpen || keyCode == kClose || keyCode == kW;
#else
  const bool waveKey = false;   // the tested values only (see the top of this file)
#endif
  if (keyCode != kU && keyCode != k0 && !waveKey) return false;
  if (!pressed) return true;
  if (keyCode == kU) {
    st().sendRequested = true;
  } else if (keyCode == k0) {
    refresh::requestClean();
    showNote("Full clean");
  } else if (keyCode == kW) {
#if defined(FREEINK_DEVICE_STICKY) && FREEINK_DEVICE_STICKY
    if (!strcmp(display.controllerName(), "SSD2677")) {
      const uint8_t m = freeink::ssd2677NextWindowMode();
      showNote("Row window: %s", m ? "on" : "off");
    } else {
      showNote("No row window here");
    }
#endif
  } else if (keyCode == kF) {
    if (display.nextQuickRate()) {
      const unsigned hz = display.quickRateHz(), n = display.quickFrames();
      showNote("Fast: %u Hz, %u frames (%u ms)", hz, n, n * 1000 / hz);
    } else {
      showNote("No rate choice here");
    }
  } else if (keyCode == kP) {
    if (display.nextQuickShape()) showNote("Fast: %s, %u frames", display.quickShape(), (unsigned)display.quickFrames());
    else showNote("No shape choice here");
  } else if ((modifiers & 0x22) || !strcmp(refresh::label(), "Clean")) {   // Clean's frames (Shift, or Clean is on)
    const int16_t n = display.quickClearFrames();
    const unsigned hz = display.quickRateHz();
    const int step = hz > 50 ? static_cast<int>((hz + 12) / 25) : 2;
    if (n < 0) {
      showNote("No Clean tuning here");
    } else {
      int want = keyCode == kClose ? (n == 0 ? step : n + step) : (n > step ? n - step : 0);
      if (want > 200) want = 200;
      if (display.setQuickClearFrames(static_cast<uint8_t>(want))) {
        if (want == 0) showNote("Clean: panel's own");
        else if (hz) showNote("Clean: %d frames (%u ms)", want, (unsigned)want * 1000 / hz);
        else showNote("Clean: %d frames", want);
      } else {
        showNote("Clean stays %d frames", (int)n);
      }
    }
  } else {
    const uint8_t n = display.quickFrames();
    if (n == 0) {
      showNote("No frame tuning here");
    } else {
      const unsigned hz = display.quickRateHz();
      const uint8_t step = hz > 50 ? static_cast<uint8_t>((hz + 12) / 25) : (!strcmp(display.controllerName(), "SSD2677") ? 1 : 2);   // about 40 ms of ink a step (one frame on the SSD2677)
      const uint8_t want = static_cast<uint8_t>(keyCode == kClose ? n + step : (n > step ? n - step : 0));
      if (display.setQuickFrames(want)) {
        if (hz) showNote("Fast: %u frames (%u ms)", (unsigned)want, (unsigned)want * 1000 / hz);
        else showNote("Fast: %u frames", (unsigned)want);
      } else {
        showNote("Fast stays %u frames", (unsigned)n);
      }
    }
  }
  return true;
}

// Main loop: the note appeared or ran out, so the editor draws its header again.
inline bool notePending() {
  State& s = st();
  if (s.note[0] && (int32_t)(s.noteUntilMs - millis()) <= 0) {
    s.note[0] = 0;
    s.noteChanged = true;
  }
  const bool c = s.noteChanged;
  s.noteChanged = false;
  return c;
}

// processAllInput, for a press it has just applied; arrivalUs is when it entered the key queue.
inline void onKeyApplied(uint32_t arrivalUs) {
  State& s = st();
  if (s.pendCount == 0) s.pendFirstUs = arrivalUs;
  s.pendLastUs = arrivalUs;
  s.pendCount++;
}

// updateScreen, before drawing the editor. A frame drawn while applied keys wait carries them.
inline void onDrawStart() {
  State& s = st();
  const uint16_t n = s.pendCount;
  s.firstUs = s.pendFirstUs;
  s.lastUs = s.pendLastUs;
  s.pendCount = 0;
  s.count = n;
  s.inFlight = n > 0;
  s.drawUs = micros();
  s.linesDrawn = 0;
  s.inc = false;
}

// drawTextEditor, just before beginRefresh.
inline void onDrawn() { st().drawnUs = micros(); }

// updateScreen, after the editor's beginRefresh returned.
inline void onPushed() { st().pushedUs = micros(); }

// main loop, when pollRefresh reports the panel idle.
inline void onIdle(const char* controller) {
  State& s = st();
  const uint32_t idle = micros();
  auto ms = [](uint32_t a, uint32_t b) { return (unsigned)((b - a + 500) / 1000); };
  char extra[96] = "";
#if defined(FREEINK_DEVICE_E1001) && FREEINK_DEVICE_E1001
  {
    const freeink::E1001LastRefresh& e = freeink::uc8179E1001LastRefresh();
    static uint32_t loggedSeq = 0;
    if (e.seq == loggedSeq) return;   // nothing new finished
    loggedSeq = e.seq;
    char wave[8];
    if (!e.partial) snprintf(wave, sizeof(wave), "full");
    else if (e.fast) snprintf(wave, sizeof(wave), "%s%s%u", e.clear ? "c" : "",
                              display.quickShape() && display.quickShape()[0] == 'o' ? "p" : "f",
                              (unsigned)e.frames);   // c = a Clear frame; p = one phase, f = two
    else snprintf(wave, sizeof(wave), "otp");
    snprintf(extra, sizeof(extra), " wave=%s hz=%u box=%ux%u@%u setup=%u drf=%u sync=%u", wave,
             (unsigned)e.rateHz, (unsigned)e.w, (unsigned)e.h, (unsigned)e.y,
             (unsigned)((e.setupUs + e.pushUs + 500) / 1000), (unsigned)((e.busyUs + 500) / 1000),
             (unsigned)((e.syncUs + 500) / 1000));
  }
  if (!s.inFlight) {   // a menu or another screen: the driver's timings only
    logf("[LAT] %s screen%s\n", controller ? controller : "?", extra);
    return;
  }
#else
  if (!s.inFlight) return;
#if defined(FREEINK_DEVICE_STICKY) && FREEINK_DEVICE_STICKY
  if (refresh::quick()) {
    const bool ssd2677 = controller && !strcmp(controller, "SSD2677");
    const uint8_t q = ssd2677 ? freeink::ssd2677LastQuickFrames() : freeink::ssd1677LastQuickFrames();
    if (q && ssd2677) {
      uint32_t us, up, uw;
      freeink::ssd2677LastQuickUs(us, up, uw);
      snprintf(extra, sizeof(extra), " wave=q%u hz=%u rows=%u stream=%u pwr=%u wavewait=%u", (unsigned)q, (unsigned)display.quickRateHz(),
               (unsigned)freeink::ssd2677LastQuickRows(), (unsigned)(us / 1000), (unsigned)(up / 1000), (unsigned)(uw / 1000));
    } else if (q) snprintf(extra, sizeof(extra), " wave=q%u hz=%u", (unsigned)q, (unsigned)display.quickRateHz());
    else snprintf(extra, sizeof(extra), " wave=stock");
  }
#elif defined(FREEINK_DEVICE_X4) && FREEINK_DEVICE_X4
  if (refresh::quick() && controller && !strcmp(controller, "SSD1677")) {   // the original X4 (an X3 has no quick)
    const uint8_t q = freeink::ssd1677LastQuickFrames();
    if (q) snprintf(extra, sizeof(extra), " wave=q%u", (unsigned)q);
    else snprintf(extra, sizeof(extra), " wave=stock");
  }
#else
  if (refresh::quick()) {
    const freeink::Uc8279X4QuickStats& q = freeink::uc8279X4QuickStats();
    snprintf(extra, sizeof(extra), " rows=%u span=%u setup=%u drf=%u sync=%u short=%u", (unsigned)q.rows, (unsigned)q.span,
             (unsigned)q.setupMs, (unsigned)q.busyMs, (unsigned)q.syncMs, (unsigned)q.usedShort);
  }
#endif
#endif
  s.inFlight = false;
  logf("[LAT] %s refresh=%s inc=%u dn=%u keys=%u wait=%u draw=%u push=%u busy=%u first=%u last=%u%s\n",
       controller ? controller : "?", refresh::present() ? refresh::label() : "-", (unsigned)s.inc,
       (unsigned)s.linesDrawn, (unsigned)s.count, ms(s.firstUs, s.drawUs), ms(s.drawUs, s.drawnUs),
       ms(s.drawnUs, s.pushedUs), ms(s.pushedUs, idle), ms(s.firstUs, idle), ms(s.lastUs, idle), extra);
}

inline void onMaintenance(const char* action, uint32_t durationMs) {
  logf("[LAT] %s %u ms\n", action, (unsigned)durationMs);
}

}  // namespace keylat

#define MS_LAT(call) keylat::call
#else
#define MS_LAT(call) do {} while (0)
#endif
