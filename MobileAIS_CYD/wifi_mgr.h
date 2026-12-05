// Wi-Fi manager: saved networks in NVS, async scan, non-blocking connect,
// fallback access point, NMEA TCP feed. Nothing here blocks the logger.
#pragma once
#include <Arduino.h>
#include <IPAddress.h>

static const int kMaxSaved = 5;
static const int kMaxScan = 20;

struct ScanNet {
  char ssid[33];
  int8_t rssi;
  bool secure;
  uint8_t channel;
};

enum WifiState { WS_OFF, WS_IDLE, WS_TRYING, WS_CONNECTED };

void wifiMgrBegin();
void wifiMgrService();

void wifiSetEnabled(bool on);  // saved in NVS; Wi-Fi is OFF by default
bool wifiEnabled();

void wifiStartScan();          // async; results appear in wifiScanAt()
bool wifiScanning();
int wifiScanCount();
const ScanNet& wifiScanAt(int i);
uint32_t wifiScanAgeMs();

// pass == nullptr: use the saved password for this SSID (or open network).
// New credentials are saved to NVS only after the connection succeeds.
void wifiConnect(const char* ssid, const char* pass);
void wifiForget(const char* ssid);
int wifiSavedCount();
const char* wifiSavedSsid(int i);
bool wifiIsSaved(const char* ssid);

WifiState wifiState();
const char* wifiStatusText();
bool wifiStaConnected();
const char* wifiStaSsid();
IPAddress wifiStaIp();
int wifiRssi();

bool wifiApOn();
const char* wifiApSsid();
const char* wifiApPass();
IPAddress wifiApIp();
void wifiNewApPass();

uint32_t wifiVersion();        // bumps on any change, for screen redraws

void wifiBroadcast(const char* line);  // NMEA TCP feed (port TCP_PORT)
int wifiTcpClients();

int rssiBars(int rssi);        // 0..4
bool wifiWebUrl(char* out, size_t n);      // v0.7.3: "http://10.0.0.x" (STA) or AP URL; false if none
void wifiStatusLine(char* out, size_t n);  // v0.7.3: serial Wi-Fi summary
