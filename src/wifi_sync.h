#pragma once

#include <cstdint>
#include "config.h"   // UIState

// Sync state machine states (exposed as int via getSyncState())
enum class SyncState : uint8_t {
  SCANNING,
  NETWORK_LIST,
  PASSWORD_ENTRY,
  CONNECTING,
  CONNECT_FAILED,
  SAVE_PROMPT,
  FORGET_PROMPT,
  CLOUD            // Wi-Fi is up: the cloud screen (src/sync/cloud_service)
};

// Lifecycle
void wifiSyncStart();       // Begin scanning (or auto-connect if saved creds)
// X4, X3: the network is chosen (and a password typed) with the keyboard on; the cloud part runs after a restart
// without Bluetooth, and leaving it restarts with the keyboard. True when loop() should restart now, onto `screen`.
bool wifiSyncRestartWanted(UIState* screen);
void wifiSyncResume();       // setup() after that restart: joins the same network and opens the cloud screen
void wifiSyncStop();         // Stop everything, WiFi off
void wifiSyncLoop();         // Poll scan/connection/HTTP
bool isWifiSyncActive();

// For UI renderer
SyncState getSyncState();
bool wifiAutoConnecting();   // connecting to a saved network by itself (the screen offers "Other network")
int  getNetworkCount();
const char* getNetworkSSID(int i);
int  getNetworkRSSI(int i);
bool isNetworkEncrypted(int i);
bool isNetworkSaved(int i);
int  getSelectedNetwork();
int  getPasswordLen();
const char* getPasswordShown();   // the typed password while "Show password" is ticked, else nullptr (dots)
const char* getSyncStatusText();

// For input handler
void syncHandleKey(uint8_t keyCode, uint8_t modifiers);

// Wi-Fi without any screen, for background cloud sync. Connects to a saved network (the last one that worked first).
enum class QuickWifi : uint8_t { Idle, Connecting, Connected, Failed };
bool wifiQuickBegin();        // false when no network is saved
QuickWifi wifiQuickPoll();    // call every loop while Connecting
void wifiQuickEnd();          // Wi-Fi off (unless the Sync or Transfer screen is using it)
// Transfer holds Wi-Fi while its screen is open: wifiQuickEnd() leaves it alone. On the hotspot no background
// connection may start at all (it would switch the radio back to joining a network).
void wifiHold(bool on);
// Call before switching Wi-Fi on. kRadioShared boards (X4, X3): Wi-Fi runs next to Bluetooth, as on v2.1. No note is
// open on a Wi-Fi screen, so the note buffers go to Wi-Fi, with full CPU and no light sleep while it runs; false when
// there is still not enough memory.
bool wifiRadioReady();
static constexpr unsigned kWifiMinFree = 60 * 1024;    // internal RAM before Wi-Fi starts (it takes about 53 KB)
static constexpr unsigned kWifiMinBlock = 16 * 1024;
// From loop(): once Wi-Fi is off and no Wi-Fi screen is open, the note buffers come back (kRadioShared). False when
// the memory is left in pieces too small for them: the caller then restarts the device with wifiRadioRestart().
bool wifiRadioLoop();
// The screen a restart comes back to: the notes list stays the notes list, any other screen becomes the main menu.
UIState wifiRadioRestartScreen(UIState current);
// Restart (X4, X3) and come back on `screen` (`why` goes to the log). No note is open on or after a Wi-Fi screen, so
// nothing is lost.
[[noreturn]] void wifiRadioRestart(UIState screen, const char* why);
// setup(): true after a restart from wifiRadioRestart(), and the screen to come back to (TRANSFER: the hotspot boot).
bool wifiRadioRestarted(UIState* screen = nullptr);
// setup(), before the note buffers (kRadioShared): the network parts that stay once Wi-Fi has run (lwIP task, event
// loop, Arduino network events, about 17 KB) are made first, low in memory, instead of in the holes of the lent
// buffers, so the buffers find their room again after Wi-Fi.
void wifiRadioBoot();
bool wifiRadioOff();   // Wi-Fi is fully off
void wifiSetHotspot(bool on);
bool wifiHotspotActive();

// Saved networks, for the Wi-Fi tab of Settings (at most 4, in stored order). The preferred one is tried first by
// background sync and Transfer.
void wifiSavedRefresh();          // read them again (after a change made elsewhere)
int  wifiSavedCount();
const char* wifiSavedSsid(int i);
bool wifiSavedPreferred(int i);
bool wifiSavedConnected(int i);   // Wi-Fi is up on this network now
void wifiSavedPrefer(int i);
void wifiSavedForget(int i);
// Add a network from Settings: the Sync screen's scan list without the automatic connect. Joining one saves it and
// returns to Settings (no cloud screen).
void wifiAddStart();
bool wifiAdding();
