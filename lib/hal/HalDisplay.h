#pragma once
#include <Arduino.h>
#include <BoardConfig.h>
#include <EInkDisplay.h>

class HalDisplay {
 public:
  using Controller = BoardConfig::DisplayController;
  Controller getController() const;
  // The driver FreeInk chose at begin() ("SSD1677", "SSD2677", ...), or nullptr before it.
  const char* controllerName() const { return einkDisplay.getControllerName(); }

  using GrayscaleMode = freeink::GrayscaleMode;
  using GrayscaleCapabilities = freeink::GrayscaleCapabilities;
  using GrayscaleBase = freeink::GrayscaleBase;
  using GrayscaleEncoding = freeink::GrayscaleEncoding;

  GrayscaleCapabilities grayscaleCapabilities(GrayscaleMode mode = GrayscaleMode::Overlay) const;

  // Constructor with pin configuration
  HalDisplay();

  // Destructor
  ~HalDisplay();

  // Refresh modes
  enum RefreshMode {
    FULL_REFRESH,  // Full refresh with complete waveform
    HALF_REFRESH,  // Half refresh (1720ms) - balanced quality and speed
    FAST_REFRESH   // Fast refresh using custom LUT
  };

  // Pass seamless=true on any path where the panel already shows the
  // content it should after begin() returns (silent reboot's popup,
  // sleep-wake with a restored buffer). Skips the wakeup-gated
  // requestResync() and defuses the SDK's X3 _x3InitialFullSyncsRemaining
  // counter; otherwise the first two paints get promoted to FULL
  // (~770ms each on X3).
  void begin(bool seamless = false);

  // Display dimensions
  static constexpr uint16_t DISPLAY_WIDTH = EInkDisplay::DISPLAY_WIDTH;
  static constexpr uint16_t DISPLAY_HEIGHT = EInkDisplay::DISPLAY_HEIGHT;
  static constexpr uint16_t DISPLAY_WIDTH_BYTES = DISPLAY_WIDTH / 8;
  static constexpr uint32_t BUFFER_SIZE = DISPLAY_WIDTH_BYTES * DISPLAY_HEIGHT;

  // Frame buffer operations
  void clearScreen(uint8_t color = 0xFF) const;
  void drawImage(const uint8_t* imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                 bool fromProgmem = false) const;
  void drawImageTransparent(const uint8_t* imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                            bool fromProgmem = false) const;

  void displayBuffer(RefreshMode mode = RefreshMode::FAST_REFRESH, bool turnOffScreen = false);
  // Non-blocking refresh (shadow-free): starts the panel waveform and returns
  // while the panel refreshes on its own. The framebuffer must stay untouched
  // until waitRefreshComplete(), and the caller must rebuild the differential
  // baseline before the next differential update (the tiled grayscale cleanup
  // does). Panels without deferral fall back to a blocking refresh.
  void displayBufferAsync(RefreshMode mode = RefreshMode::FAST_REFRESH);
  // Block until a pending deferred refresh completes (no-op when none is).
  void waitRefreshComplete();
  // True when displayBufferAsync() genuinely overlaps (panel driver defers);
  // false where it falls back to a blocking refresh.
  bool supportsAsyncRefresh() const;
  // True when an ordinary deferred B/W refresh is suitable as the base for a
  // grayscale pass. X3 needs its controller-specific grayscale base waveform.
  bool supportsAsyncGrayscaleBase() const;
  void refreshDisplay(RefreshMode mode = RefreshMode::FAST_REFRESH, bool turnOffScreen = false);

  // MicroSlate's non-blocking refresh: beginRefresh() pushes the frame and
  // returns while the panel redraws, so the main loop keeps polling keystrokes.
  // The framebuffer is free to redraw as soon as it returns. Main loop calls
  // pollRefresh() while isRefreshing(); it returns true once the panel is idle.
  // Built on FreeInk's triggerDisplayAsync()/refreshBusy().
  void beginRefresh(RefreshMode mode = RefreshMode::FAST_REFRESH, bool turnOffScreen = false);
  bool isRefreshing() const;
  bool pollRefresh();

  // Called over and over while a refresh blocks (FreeInk's busy-wait slice hook): it waits a little each call and
  // returns true, or returns false to leave the waiting to the driver. Lets the app read its buttons mid-refresh.
  void setRefreshWaitHook(bool (*hook)(int8_t busyPin, uint8_t busyLevel));

  // Output polarity. The framebuffer remains in normal polarity; inversion is
  // applied by the display driver while sending it to the panel.
  void setInverted(bool inverted);
  bool toggleInverted();
  bool isInverted() const;

  // Power management
  void deepSleep();
  // Quick (typing-speed) B/W refresh (FreeInk QuickRefresh.h): true when the driver and panel have a tested short
  // waveform. The mode is ignored where it is not supported. Panel rails held by it are released by powerOffIdle().
  bool supportsQuickRefresh() const { return einkDisplay.supportsQuickRefresh(); }
  void setQuickRefresh(freeink::QuickRefresh mode) { einkDisplay.setQuickRefresh(mode); }
  // False on glass whose Fast waveform was not tuned by a device test: the app offers beta Fast levels 1..3 there,
  // each quickBetaFrames(level) frames (0 = no such level).
  bool quickRefreshTuned() const { return einkDisplay.quickRefreshTuned(); }
  uint8_t quickBetaFrames(uint8_t level) const { return einkDisplay.quickBetaFrames(level); }
  // The controller variant from the factory data (0 = none): Settings shows it with controllerName().
  uint8_t controllerVariant() const { return BoardConfig::ACTIVE.displayControllerVariant; }
  // Test builds: the Fast waveform's frame count (0 = not tunable on this panel), changed until restart.
  uint8_t quickFrames() const { return einkDisplay.quickFrames(); }
  bool setQuickFrames(uint8_t frames) { return einkDisplay.setQuickFrames(frames); }
  const char* quickShape() const { return einkDisplay.quickShape(); }   // nullptr = no choice on this panel
  bool nextQuickShape() { return einkDisplay.nextQuickShape(); }
  int16_t quickClearFrames() const { return einkDisplay.quickClearFrames(); }   // -1 = not tunable, 0 = panel's own
  bool setQuickClearFrames(uint8_t frames) { return einkDisplay.setQuickClearFrames(frames); }
  uint16_t quickRateHz() const { return einkDisplay.quickRateHz(); }        // 0 = not tunable on this panel
  bool nextQuickRate() { return einkDisplay.nextQuickRate(); }
  // Power down panel rails held between refreshes, after an idle pause (no-op on drivers that do not hold them).
  void powerOffIdle() { einkDisplay.powerOffBetweenFrames(); }

  // Access to frame buffer
  uint8_t* getFrameBuffer() const;

  // Lend the framebuffer's ~48 KB STORAGE to a memory-hungry phase (chapter
  // builds) without freeing it: the allocation never moves, so repeated loans
  // cannot fragment the heap (free+realloc measurably did). No display calls
  // between lend and return; the panel keeps its last refreshed image. The
  // buffer comes back white — redraw fully. Returns nullptr if already lent.
  uint8_t* lendFrameBufferStorage(uint32_t* sizeOut);
  void returnFrameBufferStorage();

  // X3 grayscale preconditioning (OEM "AA-pre-BW(mid)" settle pass), windowed
  // to the gray region in physical panel coordinates (no-arg = full frame).
  // Call after the BW base frame is displayed and before the grayscale planes
  // are written; no-op on X4. See EInkDisplay::preconditionGrayscale.
  void preconditionGrayscale();
  void preconditionGrayscale(uint16_t x, uint16_t y, uint16_t w, uint16_t h);

  // Display the framebuffer as the base frame for a grayscale overlay that
  // follows. On X3, HALF fallback first requests a resync to match
  // displayBuffer(HALF); FAST fallback keeps the OEM differential base waveform
  // ("AA-pre-BW(mid)"). Other panels display normally with `fallback` mode.
  void displayGrayscaleBase(RefreshMode fallback = HALF_REFRESH, bool turnOffScreen = false);
  bool displayGrayscaleBase(GrayscaleMode mode, RefreshMode fallback = HALF_REFRESH, bool turnOffScreen = false);

  void copyGrayscaleBuffers(const uint8_t* lsbBuffer, const uint8_t* msbBuffer);
  void copyGrayscaleLsbBuffers(const uint8_t* lsbBuffer);
  void copyGrayscaleMsbBuffers(const uint8_t* msbBuffer);
  void cleanupGrayscaleBuffers(const uint8_t* bwBuffer);

  void displayGrayBuffer(bool turnOffScreen = false);

  // Tiled grayscale: stream one band of a plane (lsbPlane selects LSB/MSB RAM)
  // straight to the controller; supportsStripGrayscale() gates the path. See
  // EInkDisplay::writeGrayscalePlaneStrip.
  void writeGrayscalePlaneStrip(bool lsbPlane, const uint8_t* rows, uint16_t yStart, uint16_t numRows);
  bool supportsStripGrayscale() const;

  // True when displayGrayscaleBase() defers the base activation so the gray
  // planes join it in a single waveform (Paper Mono). Callers should then route
  // the base of a grayscale page through displayGrayscaleBase() instead of
  // displayBuffer(): a separate B/W refresh first makes the gray pass re-drive
  // the whole text body (a visible flash).
  bool combinesGrayscaleBase() const;

  // Runtime geometry passthrough
  uint16_t getDisplayWidth() const;
  uint16_t getDisplayHeight() const;
  uint16_t getDisplayWidthBytes() const;
  uint32_t getBufferSize() const;

 private:
  EInkDisplay einkDisplay;
};

extern HalDisplay display;
