// Diagnostics: event log (survives soft resets / crashes), raw packet capture, counters, serial commands and an
// on-demand Wi-Fi log page. Everything here is passive: it only records what the firmware already does.
#pragma once
#include <Arduino.h>
#include <stdarg.h>
#include <string>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <esp_system.h>

#define FW_BUILD __DATE__ " " __TIME__

namespace dg {

// ---- event log in RTC memory: kept across crashes and software resets (lost only when power is removed)
static const int LOG_N = 48, LOG_W = 72;
struct LogLine { uint32_t ms; uint16_t boot; char t[LOG_W]; };
RTC_NOINIT_ATTR static uint32_t rMagic;
RTC_NOINIT_ATTR static uint16_t rBoot;
RTC_NOINIT_ATTR static uint32_t rCount;            // total lines ever written
RTC_NOINIT_ATTR static LogLine rLog[LOG_N];
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static volatile uint32_t seq = 0;                   // bumps on every new line (screens use it to redraw)

// ---- counters
struct Counters {
  volatile uint32_t detConnects = 0, detDrops = 0, pairFail = 0, connFail = 0, phoneConnects = 0, phoneDrops = 0;
  volatile uint32_t telBad = 0, alertBad = 0, writesFwd = 0;
  volatile uint32_t lastLinkSec = 0, longestLinkSec = 0;     // length of the previous / longest detector connection
} C;
static uint32_t linkUpMs = 0, phoneUpMs = 0, wifiMs = 0;

// ---- last raw packets (RAM only)
struct Raw { uint32_t ms; char tag; char s[56]; };
static const int RAW_N = 12;
static Raw raws[RAW_N]; static int rawHead = 0, rawCnt = 0;

static const char* resetName(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON: return "power-on";   case ESP_RST_SW: return "software";  case ESP_RST_PANIC: return "CRASH(panic)";
    case ESP_RST_INT_WDT: return "CRASH(int wdt)"; case ESP_RST_TASK_WDT: return "CRASH(task wdt)"; case ESP_RST_WDT: return "CRASH(wdt)";
    case ESP_RST_BROWNOUT: return "BROWNOUT(power dip)"; case ESP_RST_DEEPSLEEP: return "deep-sleep"; case ESP_RST_EXT: return "external";
    default: return "unknown";
  }
}

// ---- drive log (T4-S3 tester builds): every log line and raw packet also goes to the built-in flash ("spiffs"
// partition, LittleFS), so a drive can be read back later. Lines are buffered in RAM and written every 5 s.
// Two files of up to 1.4 MB each (drive.log, drive.old) = the newest ~2.8 MB.
#ifndef DRIVE_LOG
#define DRIVE_LOG 0
#endif
#if DRIVE_LOG
}  // namespace dg
#include <LittleFS.h>
namespace dg {
static const size_t DL_BUF = 8192, DL_MAX = 1400000;
static char dlBuf[DL_BUF]; static size_t dlLen = 0; static uint32_t dlDropped = 0;
static bool dlOn = false; static uint32_t dlSession = 0;
static void dlAppend(char tag, const char* msg) {
  char l[200];
  int n = snprintf(l, sizeof l, "%lu.%01lu %c %s\n", (unsigned long)(millis() / 1000), (unsigned long)((millis() % 1000) / 100), tag, msg);
  if (n <= 0) return; if (n >= (int)sizeof l) n = sizeof l - 1;
  portENTER_CRITICAL(&mux);
  if (dlLen + n <= DL_BUF) { memcpy(dlBuf + dlLen, l, n); dlLen += n; } else dlDropped++;
  portEXIT_CRITICAL(&mux);
}
static void driveFlush(bool force = false) {
  static uint32_t last = 0;
  if (!dlOn) return;
  if (!force && millis() - last < 5000 && dlLen < DL_BUF * 3 / 4) return;
  last = millis();
  static char out[DL_BUF]; size_t n; uint32_t drop;
  portENTER_CRITICAL(&mux);
  n = dlLen; memcpy(out, dlBuf, n); dlLen = 0; drop = dlDropped; dlDropped = 0;
  portEXIT_CRITICAL(&mux);
  if (!n && !drop) return;
  File f = LittleFS.open("/drive.log", "a");
  if (!f) return;
  if (drop) f.printf("%lu ! %u lines dropped (buffer full)\n", (unsigned long)(millis() / 1000), (unsigned)drop);
  f.write((const uint8_t*)out, n);
  size_t sz = f.size(); f.close();
  if (sz > DL_MAX) { LittleFS.remove("/drive.old"); LittleFS.rename("/drive.log", "/drive.old"); }
}
static void driveBegin() {
  if (!LittleFS.begin(true, "/littlefs", 5, "spiffs")) { Serial.println("[drivelog] mount failed"); return; }
  Preferences p; p.begin("dlog", false); dlSession = p.getUInt("n", 0) + 1; p.putUInt("n", dlSession); p.end();
  dlOn = true;
  File f = LittleFS.open("/drive.log", "a");
  if (f) { f.printf("\n===== power-up session %u, build %s =====\n", (unsigned)dlSession, FW_BUILD); f.close(); }
}
static void driveDump() {   // print both files over USB (old first); paced so fewer bytes drop
  driveFlush(true);
  const char* names[2] = {"/drive.old", "/drive.log"};
  for (const char* nm : names) {
    File f = LittleFS.open(nm, "r"); if (!f) continue;
    Serial.printf("@FILE %s %u\n", nm, (unsigned)f.size());
    char b[256];
    while (f.available()) {
      size_t k = f.readBytes(b, sizeof b);
      uint32_t t0 = millis();
      while (Serial.availableForWrite() < (int)k && millis() - t0 < 200) delay(1);
      Serial.write((const uint8_t*)b, k); delay(2);
    }
    f.close();
  }
  Serial.println("\n@END");
}
#else
static inline void dlAppend(char, const char*) {}
static inline void driveFlush(bool = false) {}
#endif

static void add(const char* msg) {
  dlAppend('L', msg);
  portENTER_CRITICAL(&mux);
  LogLine& L = rLog[rCount % LOG_N];
  L.ms = millis(); L.boot = rBoot;
  strlcpy(L.t, msg, LOG_W);
  rCount++;
  seq = seq + 1;
  portEXIT_CRITICAL(&mux);
}
static void vlog(const char* fmt, va_list ap) {
  char b[LOG_W];
  vsnprintf(b, sizeof b, fmt, ap);
  Serial.printf("[%lu.%03lu] %s\n", (unsigned long)(millis() / 1000), (unsigned long)(millis() % 1000), b);
  add(b);
}
static void log(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vlog(fmt, ap); va_end(ap); }

static int lineCount() { return rCount < LOG_N ? (int)rCount : LOG_N; }
// i = 0 is the oldest line still held
static bool line(int i, char* out, size_t n, bool withTime = true) {
  bool ok = false;
  portENTER_CRITICAL(&mux);
  if (i >= 0 && i < lineCount()) {
    const LogLine& L = rLog[(rCount - lineCount() + i) % LOG_N];
    if (withTime) snprintf(out, n, "b%u %lu.%01lu %s", L.boot, (unsigned long)(L.ms / 1000), (unsigned long)((L.ms % 1000) / 100), L.t);
    else strlcpy(out, L.t, n);
    ok = true;
  }
  portEXIT_CRITICAL(&mux);
  return ok;
}

static void raw(char tag, const std::string& s) {
#if DRIVE_LOG
  { static std::string lastA, lastT; static uint32_t tA = 0, tT = 0;   // skip repeats (alerts repeat several times a second)
    std::string& last = tag == 'A' ? lastA : lastT; uint32_t& t = tag == 'A' ? tA : tT;
    if (s != last || millis() - t > 10000) { last = s; t = millis(); dlAppend(tag, s.c_str()); } }
#endif
  portENTER_CRITICAL(&mux);
  Raw& r = raws[rawHead]; r.ms = millis(); r.tag = tag; strlcpy(r.s, s.c_str(), sizeof r.s);
  for (char* p = r.s; *p; p++) if (*p < 32 || *p > 126) *p = '?';
  rawHead = (rawHead + 1) % RAW_N; if (rawCnt < RAW_N) rawCnt++;
  portEXIT_CRITICAL(&mux);
}

// ---- state shared with the page / screen (set from main.cpp)
static bool (*linkUpFn)() = nullptr;
static int  (*phonesFn)() = nullptr;
static void (*statsFn)(uint32_t& ok, uint32_t& bad) = nullptr;

static void statusLine(char* b, size_t n) {
  uint32_t ok = 0, bad = 0; if (statsFn) statsFn(ok, bad);
  snprintf(b, n, "up %lus heap %u min %u link %d phones %d pkt %u/%u",
           (unsigned long)(millis() / 1000), (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMinFreeHeap(),
           linkUpFn ? (int)linkUpFn() : -1, phonesFn ? phonesFn() : -1, (unsigned)ok, (unsigned)bad);
}

static void dump(Print& p, bool full = true) {
  char b[128];
  p.printf("R8 CYD diagnostics   build %s   boot #%u\n", FW_BUILD, rBoot);
  statusLine(b, sizeof b); p.println(b);
  p.printf("detector: connects %u  drops %u  pair-fail %u  connect-fail %u  last link %us  longest %us\n",
           (unsigned)C.detConnects, (unsigned)C.detDrops, (unsigned)C.pairFail, (unsigned)C.connFail,
           (unsigned)C.lastLinkSec, (unsigned)C.longestLinkSec);
  p.printf("phone: connects %u  drops %u   bad packets: tel %u alert %u   writes forwarded %u\n",
           (unsigned)C.phoneConnects, (unsigned)C.phoneDrops, (unsigned)C.telBad, (unsigned)C.alertBad, (unsigned)C.writesFwd);
  p.println("\n--- event log (oldest first; b = boot number, then seconds since that boot) ---");
  for (int i = 0; i < lineCount(); i++) { if (line(i, b, sizeof b)) p.println(b); }
  if (full) {
    p.println("\n--- last raw packets (T = telemetry, A = alerts) ---");
    portENTER_CRITICAL(&mux);
    Raw cp[RAW_N]; int n = rawCnt, h = rawHead;
    for (int i = 0; i < n; i++) cp[i] = raws[(h - n + i + RAW_N) % RAW_N];
    portEXIT_CRITICAL(&mux);
    for (int i = 0; i < n; i++) p.printf("%lu.%01lu %c %s\n", (unsigned long)(cp[i].ms / 1000), (unsigned long)((cp[i].ms % 1000) / 100), cp[i].tag, cp[i].s);
  }
}

// ---- Wi-Fi log page (only while switched on in the menu)
static WebServer web(80);
static bool wifiOn = false;
static Preferences* wp = nullptr;
static char staIp[20] = "";

static String esc(const String& s) { String o; for (char c : s) { if (c == '<') o += "&lt;"; else if (c == '&') o += "&amp;"; else o += c; } return o; }

struct StrPrint : public Print {
  String s;
  size_t write(uint8_t c) override { s += (char)c; return 1; }
  size_t write(const uint8_t* b, size_t n) override { s.concat((const char*)b, n); return n; }
};

static void pageRoot() {
  StrPrint sp; dump(sp);
  String h = "<!doctype html><html><head><meta name=viewport content='width=device-width,initial-scale=1'><title>R8 CYD log</title>"
             "<style>body{font:14px sans-serif;margin:12px}pre{background:#111;color:#ddd;padding:8px;overflow:auto;font-size:12px}"
             "input,button{font-size:16px;margin:4px 0;padding:6px}</style></head><body><h3>R8 CYD diagnostics</h3>"
             "<p><a href='/'>Refresh</a> &nbsp; <a href='/log.txt'>Plain text (copy/download)</a></p><pre>";
  h += esc(sp.s);
  h += "</pre><h4>Home Wi-Fi (optional)</h4><p>Lets the display also join your home network (shows its address on the screen). "
       "Leave blank and Save to forget.</p><form method=post action=/wifi>SSID<br><input name=s><br>Password<br><input name=p type=password><br>"
       "<button>Save</button></form></body></html>";
  web.send(200, "text/html", h);
}
static void pageText() { StrPrint sp; dump(sp); web.send(200, "text/plain", sp.s); }
static void pageWifi() {
  if (wp) { wp->putString("ssid", web.arg("s")); wp->putString("pass", web.arg("p")); }
  log("[wifi] home network %s", web.arg("s").length() ? "saved" : "cleared");
  web.sendHeader("Location", "/"); web.send(303);
}

static void wifiStart(Preferences& prefs) {
  if (wifiOn) return;
  wp = &prefs;
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP("R8CYD-LOG", "r8cyd-diag");
  String ss = prefs.getString("ssid", ""), pw = prefs.getString("pass", "");
  if (ss.length()) WiFi.begin(ss.c_str(), pw.c_str());
  web.on("/", pageRoot); web.on("/log.txt", pageText); web.on("/wifi", HTTP_POST, pageWifi);
  web.begin();
  MDNS.begin("r8cyd");
  wifiOn = true; staIp[0] = 0; wifiMs = millis();
  log("[wifi] page ON: join R8CYD-LOG (pw r8cyd-diag), open 192.168.4.1");
}
static void wifiStop() {
  if (!wifiOn) return;
  web.stop(); MDNS.end();
  WiFi.disconnect(true); WiFi.mode(WIFI_OFF);
  wifiOn = false; staIp[0] = 0;
  log("[wifi] page OFF");
}
static void wifiPoll() {
  if (!wifiOn) return;
  web.handleClient();
  if (millis() - wifiMs > 20UL * 60UL * 1000UL) { wifiStop(); return; }   // never leave the radio on while driving
  if (!staIp[0] && WiFi.status() == WL_CONNECTED) {
    snprintf(staIp, sizeof staIp, "%s", WiFi.localIP().toString().c_str());
    log("[wifi] home network joined: %s", staIp);
  }
}

// ---- serial commands (115200 baud). Single keys: l = dump log, s = status, ? = help.
// Lines starting with "!" are handled by cmdFn (settings tool: !get, !set ..., !list, !ver, !reboot).
static bool (*cmdFn)(const char* line) = nullptr;
static void serialPoll() {
  static char buf[96]; static int n = 0; static bool inCmd = false;
  while (Serial.available()) {
    int c = Serial.read();
    if (!inCmd && n == 0) {
      if (c == '!') { inCmd = true; buf[n++] = (char)c; continue; }
      if (c == 'l' || c == 'L') { dump(Serial); continue; }
      if (c == 's' || c == 'S') { char b[128]; statusLine(b, sizeof b); Serial.println(b); continue; }
      if (c == '?') { Serial.println("commands: l = dump log + raw packets, s = status line"); continue; }
      continue;
    }
    if (c == '\n' || c == '\r') {
      if (n > 1) { buf[n] = 0; if (cmdFn) { if (!cmdFn(buf + 1)) Serial.println("@ERR unknown command"); } }
      n = 0; inCmd = false; continue;
    }
    if (n < (int)sizeof buf - 1) buf[n++] = (char)c; else { n = 0; inCmd = false; }
  }
  static uint32_t t = 0;
  if (millis() - t >= 30000) { t = millis(); char b[128]; statusLine(b, sizeof b); Serial.printf("[stat] %s\n", b); }
}

static void begin() {
  const bool fresh = (rMagic != 0xD1A60001u);
  if (fresh) { rMagic = 0xD1A60001u; rBoot = 0; rCount = 0; memset(rLog, 0, sizeof rLog); }
  rBoot++;
#if DRIVE_LOG
  driveBegin();
#endif
  log("=== boot #%u: reset=%s build %s", rBoot, resetName(esp_reset_reason()), FW_BUILD);
  if (fresh) log("(log was empty: power was removed)");
}

}  // namespace dg
