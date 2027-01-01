#pragma once

#include "config.h"
#include <string>

// Device info structure for discovered devices
struct BleDeviceInfo {
  std::string address;
  std::string name;
  int rssi;
  uint8_t addressType;    // BLE address type (public/random)
  bool isHid = false;     // advertises the HID service (0x1812)
  uint16_t appearance = 0; // BLE appearance (0x03C1 = keyboard), 0 if not advertised
};

// True if the device looks like a keyboard (advertises HID or a HID/keyboard
// appearance). Classification is a hint only — never used to make a device
// permanently unreachable (see getVisibleDeviceIndices fallback).
bool bleDeviceIsLikelyKeyboard(const BleDeviceInfo& d);

// Fills idxOut with indices into the discovered-device array that should be
// shown, best first: likely keyboards, then named devices, then the rest, the
// strongest signal first within each. When showAll is false, only keyboards are
// shown; with none, only named devices; with neither, all (never an empty list).
// Reports the total, the keyboard count and how many devices the filter leaves
// out (also with showAll, so the caller knows whether a filter toggle is useful).
// Returns the number of indices written (<= maxOut).
int getVisibleDeviceIndices(bool showAll, int* idxOut, int maxOut,
                            int* outTotal, int* outKeyboards, int* outHidden);

void bleSetup();
void bleLoop();
bool blePaused();   // X4, X3: Bluetooth not started, for the Transfer hotspot or a sync (bleSkipForWifi)
// setup() instead of bleSetup() after the restart for the hotspot or a sync: no Bluetooth until the restart after it.
void bleSkipForWifi();
bool isKeyboardConnected();
bool bleConnectBusy();        // a connection was asked for or is being made (pairing code included)
uint8_t bleHeldModifiers();   // Shift/Ctrl/Alt/Win bits held now (from the last report)
BLEState getConnectionState();

// Functions for Bluetooth device management
void startDeviceScan(bool keepList = false);   // keepList: search again without emptying the list
void stopDeviceScan();
int getDiscoveredDeviceCount();
BleDeviceInfo* getDiscoveredDevices();
void connectToDevice(int deviceIndex);
void disconnectCurrentDevice();
std::string getCurrentDeviceAddress();

// Global flag to control auto-reconnect behavior
extern bool autoReconnectEnabled;
// X4, X3 while Wi-Fi runs: a keyboard that drops is not reconnected until Wi-Fi is off. A reconnect builds the
// keyboard's service objects (about 70 small blocks), and inside Wi-Fi they land where the note buffers were.
void bleHoldReconnect(bool hold);

// Max keyboards that can be stored
static constexpr int MAX_PAIRED_KEYBOARDS = 4;

// Multi-keyboard storage API
int  getPairedKeyboardCount();
bool getPairedKeyboard(int index, std::string& addr, std::string& name, uint8_t& addrType);
bool pairedKeyboardNeedsRepair(int index);   // the keyboard refused its pairing: put it in pairing mode
int  getLastUsedKeyboardIndex();   // -1 if none stored
bool removePairedKeyboard(int index);
void connectToPairedKeyboard(int index);

// The last-used keyboard (the Bluetooth screen shows it while it reconnects)
bool getStoredDevice(std::string& address, std::string& name);

// Function for getting current passkey for UI display
uint32_t getCurrentPasskey();

// BLE transmit power (dBm). Default -9 (lowest step, best battery life). Higher
// steps improve link margin for weak/distant keyboards at a continuous battery
// cost. Cycles through discrete steps; persisted in NVS. Pure BLE — portable.
const char* getBleTxPowerLabel();  // e.g. "-9 dBm (Battery)" for the settings UI
void        cycleBleTxPower(int dir);  // dir>=0: more power, dir<0: less

// Bluetooth scanning status functions
bool isDeviceScanning();
void cancelPendingConnection();
