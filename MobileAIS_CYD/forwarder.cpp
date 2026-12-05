// Remote AIS server forwarder. See forwarder.h. Uses raw lwIP sockets in non-blocking mode so
// nothing here can stall the loop (Arduino's WiFiClient::write can block up to 10 s per call).
#include "forwarder.h"
#include "wifi_mgr.h"
#include <WiFi.h>
#include <Preferences.h>
#include <lwip/sockets.h>
#include <lwip/netdb.h>
#include <fcntl.h>
#include <errno.h>

void appRadioWrite(const uint8_t* b, size_t n);   // .ino: bytes from the server to the radio (old "mux" behavior)

static FwdStatus st;
static int sock = -1;
static uint32_t connStartMs = 0, lastProgressMs = 0, downSinceMs = 0, backoffMs = 5000;
static const uint32_t kConnectTimeoutMs = 2000, kStallMs = 30000, kMaxBackoffMs = 120000, kStaleMs = 60000;

// ---- 4 KB byte ring of whole lines (about a minute of a busy coast) ----
static const int kRing = 4096;
static char ring[kRing];
static int rHead = 0, rTail = 0, rCount = 0;   // head = write, tail = read

static void ringDropLine() {   // drop the oldest whole line
  while (rCount > 0) {
    char c = ring[rTail];
    rTail = (rTail + 1) % kRing;
    rCount--;
    if (c == '\n') break;
  }
  st.linesDropped++;
}
static void ringClear() { rHead = rTail = rCount = 0; }

void fwdQueue(const char* line) {
  if (!st.enabled) return;
  if (st.state != FWD_UP && st.state != FWD_CONNECTING && st.state != FWD_RESOLVING &&
      !(st.state == FWD_WAIT && millis() - downSinceMs < kStaleMs)) return;   // down a while: don't build a stale backlog
  int n = (int)strlen(line);
  if (n <= 0 || n > 400) return;
  while (rCount + n + 2 > kRing) ringDropLine();
  for (int i = 0; i < n; i++) { ring[rHead] = line[i]; rHead = (rHead + 1) % kRing; }
  ring[rHead] = '\r'; rHead = (rHead + 1) % kRing;
  ring[rHead] = '\n'; rHead = (rHead + 1) % kRing;
  rCount += n + 2;
}

// ---- resolver task (only for host names; an IP needs no lookup) ----
static volatile bool resDone = false, resOk = false;
static volatile uint32_t resAddr = 0;
static char resHost[64];
static void resolveTask(void*) {
  struct addrinfo hints = {}, *res = nullptr;
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  bool ok = getaddrinfo(resHost, nullptr, &hints, &res) == 0 && res;
  if (ok) resAddr = ((struct sockaddr_in*)res->ai_addr)->sin_addr.s_addr;
  if (res) freeaddrinfo(res);
  resOk = ok;
  resDone = true;
  vTaskDelete(nullptr);
}

static void closeSock(const char* why) {
  if (sock >= 0) { ::close(sock); sock = -1; }
  if (why) snprintf(st.lastErr, sizeof(st.lastErr), "%s", why);
  if (st.state == FWD_UP && millis() - st.upSinceMs > 60000) backoffMs = 5000;   // was a good connection
  st.state = FWD_WAIT;
  downSinceMs = millis();
  st.nextTryMs = millis() + backoffMs;
  backoffMs = backoffMs * 2 > kMaxBackoffMs ? kMaxBackoffMs : backoffMs * 2;
  if (why) Serial.printf("AIS server: %s (retry in %lus)\n", why, (unsigned long)((st.nextTryMs - millis()) / 1000));
}

static void startConnect(uint32_t addr) {
  sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (sock < 0) { closeSock("no socket"); return; }
  int fl = fcntl(sock, F_GETFL, 0);
  fcntl(sock, F_SETFL, fl | O_NONBLOCK);
  int one = 1;
  setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  setsockopt(sock, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
  int idle = 30, intvl = 10, cnt = 3;
  setsockopt(sock, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
  setsockopt(sock, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof(intvl));
  setsockopt(sock, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof(cnt));
  struct sockaddr_in sa = {};
  sa.sin_family = AF_INET;
  sa.sin_port = htons(st.port);
  sa.sin_addr.s_addr = addr;
  int r = ::connect(sock, (struct sockaddr*)&sa, sizeof(sa));
  if (r < 0 && errno != EINPROGRESS) { closeSock("connect failed"); return; }
  st.state = FWD_CONNECTING;
  connStartMs = millis();
}

static void beginTry() {
  st.lastTryMs = millis();
  struct in_addr a;
  if (inet_aton(st.host, &a)) { startConnect(a.s_addr); return; }
  strncpy(resHost, st.host, sizeof(resHost) - 1);
  resDone = resOk = false;
  if (xTaskCreate(resolveTask, "fwd_dns", 4096, nullptr, 1, nullptr) != pdPASS) { closeSock("dns task"); return; }
  st.state = FWD_RESOLVING;
  connStartMs = millis();
}

static void loadCfg() {
  Preferences p;
  p.begin("fwd", true);
  st.enabled = p.getBool("on", true);
  st.radioRx = p.getBool("rx", true);
  String h = p.getString("host", FWD_DEFAULT_HOST);
  st.port = p.getUShort("port", FWD_DEFAULT_PORT);
  p.end();
  snprintf(st.host, sizeof(st.host), "%s", h.length() ? h.c_str() : FWD_DEFAULT_HOST);
  if (!st.port) st.port = FWD_DEFAULT_PORT;
}

void fwdBegin() {
  memset(&st, 0, sizeof(st));
  loadCfg();
  st.state = st.enabled ? FWD_NO_WIFI : FWD_OFF;
  snprintf(st.lastErr, sizeof(st.lastErr), "-");
}

void fwdConfigure(const char* host, uint16_t port, bool enabled, bool radioRx) {
  Preferences p;
  p.begin("fwd", false);
  if (host && host[0]) p.putString("host", host);
  if (port) p.putUShort("port", port);
  p.putBool("on", enabled);
  p.putBool("rx", radioRx);
  p.end();
  if (sock >= 0) { ::close(sock); sock = -1; }
  ringClear();
  loadCfg();
  backoffMs = 5000;
  st.state = st.enabled ? FWD_NO_WIFI : FWD_OFF;
  st.nextTryMs = 0;
  Serial.printf("AIS server set to %s:%u (%s)\n", st.host, st.port, st.enabled ? "on" : "off");
}

static void sendSome() {
  int budget = 2920;   // two TCP segments per loop pass at most
  while (rCount > 0 && budget > 0) {
    int chunk = rTail + rCount <= kRing ? rCount : kRing - rTail;   // contiguous part
    if (chunk > budget) chunk = budget;
    int r = ::send(sock, ring + rTail, chunk, MSG_DONTWAIT);
    if (r > 0) {
      for (int i = 0; i < r; i++) if (ring[(rTail + i) % kRing] == '\n') st.linesSent++;
      rTail = (rTail + r) % kRing;
      rCount -= r;
      budget -= r;
      st.bytesSent += r;
      st.lastSendMs = lastProgressMs = millis();
      continue;
    }
    if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      if (millis() - lastProgressMs > kStallMs) closeSock("server not reading (stalled)");
      return;
    }
    closeSock("send error");
    return;
  }
  if (rCount == 0) lastProgressMs = millis();
}

static void recvSome() {
  uint8_t b[128];
  int r = ::recv(sock, b, sizeof(b), MSG_DONTWAIT);
  if (r > 0) { st.rxBytes += r; if (st.radioRx) appRadioWrite(b, r); return; }
  if (r == 0) { closeSock("server closed the connection"); return; }
  if (errno != EAGAIN && errno != EWOULDBLOCK) closeSock("receive error");
}

void fwdService() {
  uint32_t now = millis();
  st.queued = rCount;
  if (!st.enabled) { if (sock >= 0) closeSock(nullptr); st.state = FWD_OFF; return; }
  if (!wifiStaConnected()) {
    if (sock >= 0) { ::close(sock); sock = -1; }
    if (st.state != FWD_NO_WIFI && st.state != FWD_RESOLVING) { st.state = FWD_NO_WIFI; downSinceMs = now; ringClear(); }
    return;
  }
  switch (st.state) {
    case FWD_OFF:
    case FWD_NO_WIFI:
      st.state = FWD_WAIT;
      st.nextTryMs = now + 1500;   // let DHCP/routing settle after joining
      downSinceMs = now;
      break;
    case FWD_WAIT:
      if ((int32_t)(now - st.nextTryMs) >= 0) beginTry();
      break;
    case FWD_RESOLVING:
      if (resDone) {
        if (resOk) startConnect(resAddr);
        else closeSock("host name not found");
      } else if (now - connStartMs > 8000) closeSock("host name lookup timeout");   // task finishes on its own
      break;
    case FWD_CONNECTING: {
      fd_set w, e;
      FD_ZERO(&w); FD_ZERO(&e);
      FD_SET(sock, &w); FD_SET(sock, &e);
      struct timeval tv = {0, 0};   // poll, never wait
      int r = ::select(sock + 1, nullptr, &w, &e, &tv);
      if (r > 0) {
        int err = 0;
        socklen_t len = sizeof(err);
        getsockopt(sock, SOL_SOCKET, SO_ERROR, &err, &len);
        if (err) { char m[40]; snprintf(m, sizeof(m), "connect: %s", err == ECONNREFUSED ? "refused" : (err == EHOSTUNREACH ? "no route" : "error")); closeSock(m); break; }
        st.state = FWD_UP;
        st.upSinceMs = lastProgressMs = now;
        st.connects++;
        snprintf(st.lastErr, sizeof(st.lastErr), "-");
        Serial.printf("AIS server connected %s:%u\n", st.host, st.port);
      } else if (now - connStartMs > kConnectTimeoutMs) {
        closeSock("connect timeout (2 s)");
      }
      break;
    }
    case FWD_UP:
      sendSome();
      if (sock >= 0) recvSome();
      break;
  }
}

const FwdStatus& fwdStatus() { st.queued = rCount; return st; }

const char* fwdStateName(FwdState s) {
  switch (s) {
    case FWD_OFF: return "off";
    case FWD_NO_WIFI: return "no Wi-Fi";
    case FWD_WAIT: return "retry wait";
    case FWD_RESOLVING: return "looking up";
    case FWD_CONNECTING: return "connecting";
    case FWD_UP: return "connected";
  }
  return "?";
}

void fwdShortText(char* out, size_t n) {
  const FwdStatus& s = st;
  char b[12];
  uint64_t k = s.bytesSent;
  if (k >= 1048576) snprintf(b, sizeof(b), "%.1fM", k / 1048576.0);
  else snprintf(b, sizeof(b), "%luK", (unsigned long)(k / 1024));
  switch (s.state) {
    case FWD_UP: {
      uint32_t ago = (millis() - s.lastSendMs) / 1000;
      snprintf(out, n, "SRV up  sent %s  %lus ago", b, (unsigned long)(ago > 999 ? 999 : ago));
      break;
    }
    case FWD_WAIT: {
      int32_t in = (int32_t)(s.nextTryMs - millis()) / 1000;
      snprintf(out, n, "SRV down, retry %lds", (long)(in < 0 ? 0 : in));
      break;
    }
    case FWD_CONNECTING: case FWD_RESOLVING: snprintf(out, n, "SRV connecting..."); break;
    case FWD_NO_WIFI: snprintf(out, n, "SRV waits for Wi-Fi"); break;
    default: snprintf(out, n, "SRV off"); break;
  }
}
