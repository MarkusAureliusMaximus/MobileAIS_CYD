#include "wifi_mgr.h"
#include "config.h"
#include "web.h"
#include <WiFi.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <esp_random.h>
#include <esp_mac.h>
#include <lwip/sockets.h>
#include <errno.h>

static bool enabled = false;
static bool started = false;
static WifiState state = WS_OFF;
static char statusText[64] = "Wi-Fi off";
static uint32_t version = 1;

// saved networks (RAM copy of NVS)
static char savedSsid[kMaxSaved][33];
static char savedPass[kMaxSaved][65];
static int savedN = 0;

// scan
static ScanNet scanNets[kMaxScan];
static int scanN = 0;
static bool scanning = false;
static uint32_t scanDoneMs = 0;

// connect state machine
static int tryIdx = -1;            // index into saved list, -1 = manual
static char trySsid[33] = "";
static char tryPass[65] = "";
static bool tryIsNew = false;      // manual credentials, save on success
static uint32_t tryStartMs = 0;
static uint32_t nextCycleMs = 0;
static volatile uint8_t lastReason = 0;
static char staSsid[33] = "";

// fallback AP
static bool apOn = false;
static char apSsid[24] = "";
static char apPass[16] = "";
static uint32_t apStopAt = 0;

static bool mdnsOk = false;
static WiFiServer tcpServer(TCP_PORT);
static WiFiClient tcpClients[3];
static uint32_t tcpLastOk[3];   // last time a whole line went out to that client
static int tcpCount = 0;

static const uint32_t kTryMs = 15000;
static const uint32_t kRetryCycleMs = 60000;
static const uint32_t kApLingerMs = 120000;  // keep AP 2 min after joining a network

static void bump() { version++; }
static void startAp();
static void setStatus(const char* fmt, const char* a = "") {
  snprintf(statusText, sizeof(statusText), fmt, a);
  bump();
}

int rssiBars(int r) {
  if (r >= -55) return 4;
  if (r >= -65) return 3;
  if (r >= -75) return 2;
  if (r >= -85) return 1;
  return 0;
}

// ---------------- NVS ----------------
static void loadSaved() {
  Preferences p;
  p.begin("wifi", true);
  enabled = p.getBool("on", false);
  savedN = constrain((int)p.getUChar("n", 0), 0, kMaxSaved);
  for (int i = 0; i < savedN; i++) {
    char k[4];
    snprintf(k, sizeof(k), "s%d", i);
    p.getString(k, savedSsid[i], sizeof(savedSsid[i]));
    snprintf(k, sizeof(k), "p%d", i);
    p.getString(k, savedPass[i], sizeof(savedPass[i]));
  }
  p.getString("appw", apPass, sizeof(apPass));
  p.end();
}

static void storeSaved() {
  Preferences p;
  p.begin("wifi", false);
  p.putUChar("n", savedN);
  for (int i = 0; i < kMaxSaved; i++) {
    char ks[4], kp[4];
    snprintf(ks, sizeof(ks), "s%d", i);
    snprintf(kp, sizeof(kp), "p%d", i);
    if (i < savedN) { p.putString(ks, savedSsid[i]); p.putString(kp, savedPass[i]); }
    else { p.remove(ks); p.remove(kp); }
  }
  p.end();
  bump();
}

static int findSaved(const char* ssid) {
  for (int i = 0; i < savedN; i++) if (strcmp(savedSsid[i], ssid) == 0) return i;
  return -1;
}

static void saveFront(const char* ssid, const char* pass) {
  int i = findSaved(ssid);
  if (i < 0) i = (savedN < kMaxSaved) ? savedN++ : kMaxSaved - 1;  // drop the oldest when full
  for (int j = i; j > 0; j--) {
    strcpy(savedSsid[j], savedSsid[j - 1]);
    strcpy(savedPass[j], savedPass[j - 1]);
  }
  strncpy(savedSsid[0], ssid, 32); savedSsid[0][32] = 0;
  strncpy(savedPass[0], pass, 64); savedPass[0][64] = 0;
  storeSaved();
}

void wifiForget(const char* ssid) {
  int i = findSaved(ssid);
  if (i < 0) return;
  for (int j = i; j < savedN - 1; j++) {
    strcpy(savedSsid[j], savedSsid[j + 1]);
    strcpy(savedPass[j], savedPass[j + 1]);
  }
  savedN--;
  storeSaved();
  if (state == WS_CONNECTED && strcmp(staSsid, ssid) == 0) {
    WiFi.disconnect(false);
    state = WS_IDLE;
    nextCycleMs = millis() + 500;
  }
  setStatus("Forgot %s", ssid);
}

int wifiSavedCount() { return savedN; }
const char* wifiSavedSsid(int i) { return (i >= 0 && i < savedN) ? savedSsid[i] : ""; }
bool wifiIsSaved(const char* ssid) { return findSaved(ssid) >= 0; }

void wifiNewApPass() {
  static const char kAlpha[] = "abcdefghjkmnpqrstuvwxyz23456789";  // no 0/O/1/l/i
  for (int i = 0; i < 10; i++) apPass[i] = kAlpha[esp_random() % (sizeof(kAlpha) - 1)];
  apPass[10] = 0;
  Preferences p;
  p.begin("wifi", false);
  p.putString("appw", apPass);
  p.end();
  if (apOn) {  // restart the AP with the new password
    WiFi.softAPdisconnect(false);
    apOn = false;
    if (state != WS_CONNECTED) startAp();
  }
  bump();
}

// ---------------- events ----------------
static void onWifiEvent(arduino_event_id_t ev, arduino_event_info_t info) {
  if (ev == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
    uint8_t r = info.wifi_sta_disconnected.reason;
    if (r != 8) lastReason = r;  // 8 = ASSOC_LEAVE, caused by our own disconnect()
  }
}

// ---------------- AP ----------------
static void startAp() {
  if (apOn) return;
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(apSsid, apPass);
  WiFi.setTxPower(WIFI_TX_POWER);
  apOn = true;
  apStopAt = 0;
  Serial.printf("Fallback AP %s up at %s\n", apSsid, WiFi.softAPIP().toString().c_str());
  bump();
}

static void stopAp() {
  if (!apOn) return;
  WiFi.softAPdisconnect(false);
  WiFi.mode(WIFI_STA);
  apOn = false;
  bump();
}

// ---------------- connect ----------------
static void beginTry(const char* ssid, const char* pass, int idx, bool isNew) {
  strncpy(trySsid, ssid, 32); trySsid[32] = 0;
  strncpy(tryPass, pass ? pass : "", 64); tryPass[64] = 0;
  tryIdx = idx;
  tryIsNew = isNew;
  WiFi.disconnect(false);
  lastReason = 0;
  WiFi.begin(trySsid, tryPass[0] ? tryPass : nullptr);
  tryStartMs = millis();
  state = WS_TRYING;
  setStatus("Connecting to %s...", trySsid);
}

void wifiConnect(const char* ssid, const char* pass) {
  if (!enabled) wifiSetEnabled(true);
  if (!ssid || !ssid[0]) return;
  int i = findSaved(ssid);
  if (pass == nullptr) beginTry(ssid, i >= 0 ? savedPass[i] : "", i, false);
  else beginTry(ssid, pass, -1, true);
}

static void nextSaved() {
  int start = (tryIdx < 0) ? 0 : tryIdx + 1;
  if (start < savedN) {
    beginTry(savedSsid[start], savedPass[start], start, false);
    return;
  }
  // tried everything: fall back to the AP and retry later
  WiFi.disconnect(false);
  state = WS_IDLE;
  tryIdx = -1;
  nextCycleMs = millis() + kRetryCycleMs;
  startAp();
  setStatus(savedN ? "No saved network found. AP on." : "No saved networks. AP on.");
}

static const char* reasonText(uint8_t r) {
  switch (r) {
    case 2: case 15: case 202: case 204: return "wrong password?";
    case 201: return "network not found";
    case 0: return "timeout";
    default: return "failed";
  }
}

// ---------------- scan ----------------
void wifiStartScan() {
  if (!enabled) wifiSetEnabled(true);
  if (scanning) return;
  if (state == WS_TRYING) {  // a scan can't run during a join attempt; resume after
    WiFi.disconnect(false);
    state = WS_IDLE;
    tryIdx = -1;
    nextCycleMs = millis() + 8000;
  }
  int r = WiFi.scanNetworks(true /*async*/, false /*hidden*/);
  scanning = (r == WIFI_SCAN_RUNNING || r >= 0);
  setStatus(scanning ? "Scanning..." : "Scan failed to start");
}

static void collectScan() {
  int n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING) return;
  scanning = false;
  scanN = 0;
  if (n < 0) { setStatus("Scan failed"); return; }
  for (int i = 0; i < n; i++) {
    String s = WiFi.SSID(i);
    if (s.length() == 0) continue;
    int8_t r = WiFi.RSSI(i);
    int dup = -1;
    for (int j = 0; j < scanN; j++) if (s.equals(scanNets[j].ssid)) dup = j;
    if (dup >= 0) { if (r > scanNets[dup].rssi) scanNets[dup].rssi = r; continue; }
    if (scanN >= kMaxScan) continue;
    ScanNet& sn = scanNets[scanN++];
    strncpy(sn.ssid, s.c_str(), 32); sn.ssid[32] = 0;
    sn.rssi = r;
    sn.secure = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
    sn.channel = (uint8_t)WiFi.channel(i);
  }
  WiFi.scanDelete();
  for (int a = 0; a < scanN; a++)  // strongest first
    for (int b = a + 1; b < scanN; b++)
      if (scanNets[b].rssi > scanNets[a].rssi) { ScanNet t = scanNets[a]; scanNets[a] = scanNets[b]; scanNets[b] = t; }
  scanDoneMs = millis();
  char m[40];
  snprintf(m, sizeof(m), "Found %d networks", scanN);
  setStatus("%s", m);
}

bool wifiScanning() { return scanning; }
int wifiScanCount() { return scanN; }
const ScanNet& wifiScanAt(int i) { return scanNets[constrain(i, 0, kMaxScan - 1)]; }
uint32_t wifiScanAgeMs() { return scanDoneMs ? millis() - scanDoneMs : UINT32_MAX; }

// ---------------- on/off ----------------
static void startWifi() {
  if (started) return;
  WiFi.persistent(false);       // we keep credentials ourselves
  WiFi.setAutoReconnect(false); // and run our own reconnect logic
  WiFi.onEvent(onWifiEvent);
  WiFi.mode(WIFI_STA);
  WiFi.setHostname("mobileais");
  WiFi.setTxPower(WIFI_TX_POWER);
  tcpServer.begin();
  webBegin();
  mdnsOk = MDNS.begin("mobileais");
  if (mdnsOk) MDNS.addService("http", "tcp", 80);
  started = true;
  state = WS_IDLE;
  tryIdx = -1;
  if (savedN) nextSaved();
  else { startAp(); setStatus("No saved networks. AP on."); }
}

static void stopWifi() {
  if (!started) return;
  for (auto& c : tcpClients) c.stop();
  MDNS.end();
  mdnsOk = false;
  WiFi.scanDelete();
  scanning = false;
  WiFi.disconnect(true);
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
  apOn = false;
  started = false;
  state = WS_OFF;
  staSsid[0] = 0;
  setStatus("Wi-Fi off");
}

void wifiSetEnabled(bool on) {
  enabled = on;
  Preferences p;
  p.begin("wifi", false);
  p.putBool("on", on);
  p.end();
  if (on) startWifi();
  else stopWifi();
  bump();
}

bool wifiEnabled() { return enabled; }

void wifiMgrBegin() {
  loadSaved();
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);  // works before Wi-Fi is started
  snprintf(apSsid, sizeof(apSsid), "MobileAIS-%02X%02X", mac[4], mac[5]);
  if (strlen(apPass) < 8) wifiNewApPass();  // random per board, made on first boot
  if (enabled) startWifi();
}

// ---------------- service ----------------
void wifiMgrService() {
  if (!started) return;
  uint32_t now = millis();
  if (scanning) collectScan();

  if (state == WS_TRYING && !scanning) {
    if (WiFi.status() == WL_CONNECTED) {
      state = WS_CONNECTED;
      strncpy(staSsid, trySsid, 32); staSsid[32] = 0;
      if (tryIsNew) saveFront(trySsid, tryPass);
      memset(tryPass, 0, sizeof(tryPass));
      if (apOn) apStopAt = now + kApLingerMs;
      Serial.printf("WiFi joined %s  IP %s\n", staSsid, WiFi.localIP().toString().c_str());
      char m[64];
      snprintf(m, sizeof(m), "Connected to %s", staSsid);
      setStatus("%s", m);
    } else if (now - tryStartMs > kTryMs ||
               (lastReason && now - tryStartMs > 3000 && WiFi.status() != WL_IDLE_STATUS)) {
      char m[64];
      snprintf(m, sizeof(m), "%.24s: %s", trySsid, reasonText(lastReason));
      Serial.println(m);
      bool manual = tryIsNew;
      memset(tryPass, 0, sizeof(tryPass));
      if (manual) {  // keep the message on screen; resume saved networks later
        WiFi.disconnect(false);
        state = WS_IDLE;
        tryIdx = -1;
        nextCycleMs = now + 20000;
        if (!apOn && savedN == 0) startAp();
        setStatus("%s", m);
      } else {
        nextSaved();
      }
    }
  } else if (state == WS_CONNECTED) {
    if (WiFi.status() != WL_CONNECTED) {
      setStatus("Lost %s, reconnecting", staSsid);
      staSsid[0] = 0;
      state = WS_IDLE;
      tryIdx = -1;
      nextCycleMs = now + 2000;
    } else if (apOn && apStopAt && now > apStopAt) {
      stopAp();
    }
  } else if (state == WS_IDLE && !scanning && now > nextCycleMs) {
    tryIdx = -1;
    if (savedN) nextSaved();
    else { startAp(); nextCycleMs = now + kRetryCycleMs; }
  }

  // TCP NMEA feed
  WiFiClient nc = tcpServer.accept();
  if (nc) {
    bool placed = false;
    for (int i = 0; i < 3; i++)
      if (!tcpClients[i] || !tcpClients[i].connected()) { tcpClients[i] = nc; tcpLastOk[i] = now; placed = true; break; }
    if (!placed) nc.stop();
  }
  int n = 0;
  for (auto& c : tcpClients) if (c && c.connected()) n++;
  tcpCount = n;

  webService();
}

// v0.7: non-blocking. WiFiClient::println() can block up to 10 s per write when a client stops
// reading (a sleeping phone app), which froze the whole loop. Now a full socket buffer just skips
// that line for that client, and a client that hasn't taken a line for 30 s is dropped.
void wifiBroadcast(const char* line) {
  if (!started || tcpCount == 0) return;
  char b[420];
  int n = snprintf(b, sizeof(b), "%s\r\n", line);
  if (n <= 0 || n >= (int)sizeof(b)) return;
  uint32_t now = millis();
  for (int i = 0; i < 3; i++) {
    WiFiClient& c = tcpClients[i];
    if (!c || !c.connected()) continue;
    int r = ::send(c.fd(), b, n, MSG_DONTWAIT);
    if (r == n) { tcpLastOk[i] = now; continue; }
    if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      if (now - tcpLastOk[i] > 30000) { Serial.println("TCP feed: client not reading for 30 s, dropped"); c.stop(); }
      continue;
    }
    c.stop();   // error, or a partial line (the stream would be corrupt)
  }
}

int wifiTcpClients() { return tcpCount; }
WifiState wifiState() { return state; }
const char* wifiStatusText() { return statusText; }
bool wifiStaConnected() { return state == WS_CONNECTED; }
const char* wifiStaSsid() { return staSsid; }
IPAddress wifiStaIp() { return WiFi.localIP(); }
int wifiRssi() { return state == WS_CONNECTED ? WiFi.RSSI() : -127; }
bool wifiApOn() { return apOn; }
const char* wifiApSsid() { return apSsid; }
const char* wifiApPass() { return apPass; }
IPAddress wifiApIp() { return WiFi.softAPIP(); }
uint32_t wifiVersion() { return version; }

// v0.7.3: one-line Wi-Fi summary for the serial report, and the URL to type
bool wifiWebUrl(char* out, size_t n) {
  if (state == WS_CONNECTED) { snprintf(out, n, "http://%s", WiFi.localIP().toString().c_str()); return true; }
  if (apOn) { snprintf(out, n, "http://%s", WiFi.softAPIP().toString().c_str()); return true; }
  snprintf(out, n, "-");
  return false;
}
void wifiStatusLine(char* out, size_t n) {
  if (!started) { snprintf(out, n, "wifi=off"); return; }
  char url[40];
  wifiWebUrl(url, sizeof(url));
  const char* st = state == WS_CONNECTED ? "sta" : (state == WS_TRYING ? "joining" : "idle");
  snprintf(out, n, "wifi=%s ssid=\"%s\" ip=%s rssi=%d ap=%s ap_ip=%s mdns=%s url=%s/ (%s)", st,
           state == WS_CONNECTED ? staSsid : (state == WS_TRYING ? trySsid : ""),
           state == WS_CONNECTED ? WiFi.localIP().toString().c_str() : "-", wifiRssi(), apOn ? apSsid : "off",
           apOn ? WiFi.softAPIP().toString().c_str() : "-", mdnsOk ? "mobileais.local" : "off", url, statusText);
}
