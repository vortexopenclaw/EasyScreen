// Uniden R8W display for the ESP32-2432S028R (CYD, 2.8" ILI9341, 320x240).
// Connects to the detector over BLE, subscribes to the telemetry and alert characteristics, and draws
// them in a layout modelled on the detector's own screen. Optional relay: also presents itself to a phone
// app as a copy of the detector (see RELAY below).

#include <Arduino.h>
#include <stdarg.h>
#include <Preferences.h>
#ifndef T4S3
#define T4S3 0                 // 1 = LilyGO T4-S3 (AMOLED) build, 0 = CYD
#endif
#if !T4S3
#include <TFT_eSPI.h>
#endif
#include <string>

#include "r8_protocol.h"
#include "uniden_settings.h"
#include "diag.h"
#if !T4S3                       // the T4-S3's left box follows the detector's own setting; no logo pictures there
#if __has_include("custom_logo1.h")
#include "custom_logo1.h"      // made by tools/make_logo.py: LOGO1_W, LOGO1_H, LOGO1_DATA (RGB565)
#define HAVE_LOGO1 1
#endif
#if __has_include("brands.h")
#include "brands.h"            // made by tools/make_brands.py: BRANDS[] (name, w, h, RGB565 data), BRAND_COUNT
#define HAVE_BRANDS 1
#endif
#if __has_include("custom_logo2.h")
#include "custom_logo2.h"
#define HAVE_LOGO2 1
#endif
#endif  // !T4S3
#if T4S3
#include "t4s3_lvgl.h"         // native LVGL 8.4 UI at the AMOLED's own resolution (UI itself: t4s3_ui.h)
#else
#include "touch.h"
#endif

#ifndef DEMO_MODE
#define DEMO_MODE 0
#endif
// Real build: the menu closes itself when an alert/camera warning arrives, so it can't hide one.
// Demo build: fake alerts never stop, so the menu is allowed to stay open.
#ifndef MENU_CLOSE_ON_ALERT
#if DEMO_MODE
#define MENU_CLOSE_ON_ALERT 0
#else
#define MENU_CLOSE_ON_ALERT 1
#endif
#endif
#ifndef R8_ADDRESS
#define R8_ADDRESS ""          // empty = match by name (contains "R8" or "Uniden")
#endif
#ifndef TFT_ROT
#define TFT_ROT 1              // 1 or 3 (landscape, 180 degrees apart)
#endif
// HUD (windshield reflection) mode: the controller flips the picture left-to-right.
// Press the BOOT button while running to toggle; the choice is remembered across power cycles.
// HUD_MIRROR_DEFAULT is the starting value on a board that has never stored a choice.
#ifndef HUD_MIRROR_DEFAULT
#define HUD_MIRROR_DEFAULT 0
#endif
// TFT_eSPI's mirrored landscape orientations are 7 (mirror of 1) and 5 (mirror of 3).
// If mirror mode shows the picture UPSIDE DOWN instead of left-right flipped, build with
// -DHUD_MIRROR_ROT=5 (when TFT_ROT is 1) or -DHUD_MIRROR_ROT=7 (when TFT_ROT is 3).
#ifndef HUD_MIRROR_ROT
#define HUD_MIRROR_ROT ((TFT_ROT) == 1 ? 7 : 5)
#endif
#define BOOT_BUTTON_PIN 0
#define BL_PIN 21              // CYD backlight
#define BL_CH 0                // LEDC (PWM) channel for brightness

#if !DEMO_MODE
#include <NimBLEDevice.h>
#endif

#if !T4S3
TFT_eSPI tft;
#endif

// ------------------------------------------------------------------ colours
#define RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
#define C_BG      0x0000
#define C_RED     RGB(255, 30, 20)
#define C_DIMRED  RGB(120, 20, 15)
#define C_AMBER   RGB(255, 190, 0)
#define C_YELLOW  RGB(255, 215, 0)
#define C_ORANGE  RGB(255, 140, 0)
#define C_GREEN   RGB(60, 230, 90)
#define C_DIMGRN  RGB(20, 110, 40)
#define C_GRAY    RGB(130, 130, 130)
#define C_UNLIT   RGB(36, 36, 36)

// ------------------------------------------------------------------ shared state
struct Shared {
  r8::Telemetry tel;
  r8::AlertSnapshot alerts;
  bool connected = false;
  uint32_t telMs = 0;
  uint32_t pktOk = 0, pktBad = 0, notifyCount = 0;   // telemetry packets decoded / not decodable / via notification
  char lastRaw[48] = "";                             // last raw telemetry text, for on-screen diagnostics
  r8::DetSettings det;                               // the detector's display settings (Settings1), defaults until read
  uint32_t detSeq = 0;                               // bumps whenever det changes
};
static Shared g;
static SemaphoreHandle_t gLock;

// Radar link on/off (menu). Off = scan/connect stops and any open connection is dropped, which
// frees the detector for another app (e.g. HighwayRadar on the phone). Always ON at power-up.
static volatile bool gLinkEnabled = true;

struct Guard {
  Guard() { xSemaphoreTake(gLock, portMAX_DELAY); }
  ~Guard() { xSemaphoreGive(gLock); }
};


// Short on-screen trace of the connect steps (shown while linked but no data), also echoed to serial.
static char gDiag[12][46];
static volatile uint32_t gDiagSeq = 0;
static void dlog(const char* fmt, ...) {
  char b[72];
  va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
  dg::log("%s", b);                                   // event log (Diagnostics menu, Wi-Fi page, serial)
  uint32_t i = gDiagSeq;
  if (i < 12) { strlcpy(gDiag[i], b, sizeof gDiag[0]); }
  else { for (int k = 1; k < 12; k++) memcpy(gDiag[k-1], gDiag[k], sizeof gDiag[0]); strlcpy(gDiag[11], b, sizeof gDiag[0]); }
  gDiagSeq = i + 1;
}

// Relay mode: the CYD also acts as a Bluetooth copy of the detector so a phone app (HighwayRadar) can
// connect to the CYD while the CYD holds the real detector's single connection.
#ifndef RELAY
#define RELAY 1
#endif
// Forward writes from the phone app (mute, lockouts, settings) to the real detector. 0 = data flows one way only.
#ifndef RELAY_FORWARD_WRITES
#define RELAY_FORWARD_WRITES 1
#endif
static volatile int gPhone = 0;   // phones connected to the relay over an encrypted link with a bond (the only ones served)
static char gModelTxt[8] = "";    // detector model for the status line ("R8W"), set by the BLE task

// Phone pairing works like the detector's own BT Pairing mode: a phone can only pair (bond) while the display is in
// pairing mode. The window opens for PAIR_BOOT_MS at power-up when no phone is paired yet, and for PAIR_MENU_MS from the
// menu ("Pair phone") or USB "!pair". Bonded phones reconnect any time. Phones that aren't bonded never get data and are
// disconnected (see the relay below).
static const uint32_t PAIR_BOOT_MS = 180000, PAIR_MENU_MS = 120000;
static const int MAX_PHONE_BONDS = 4;           // oldest phone bond goes when a fifth phone pairs; detector bonds never do
static volatile bool gPairOn = false;
static volatile uint32_t gPairUntil = 0;
static volatile int gPhoneBonds = -1;           // phones paired with the display (-1 = not known yet)
static volatile bool gForgetReq = false;        // menu / "!forgetphones": delete every phone bond (BLE task / loop does it)
static volatile bool gFindDetReq = false;       // menu "Detector > Find new" / "!finddet": forget the saved detector, reboot, scan
static bool pairingActive() { return gPairOn && (int32_t)(gPairUntil - millis()) > 0; }
static int pairingSecsLeft() { return pairingActive() ? (int)((gPairUntil - millis() + 999) / 1000) : 0; }
static void pairingClose(const char* why);
static void pairingOpen(uint32_t ms, const char* why);
// Screenshot / presentation mode ("!set shot 1", not saved): the demo build looks like real use (detector model and a
// connected phone in the status bar instead of the DEMO text, a steady speed).
static bool gShot = false;

// On-screen MUTE button during an alert. It writes "BTreqMUTE:1" / "BTreqMUTE:0" to the detector's command
// characteristic (commands taken from the public protocol notes; UNVERIFIED on a real R8W). Needs the relay build
// (it owns the command characteristic). -DMUTE_BUTTON=0 removes the button.
#ifndef MUTE_BUTTON
#define MUTE_BUTTON 0
#endif
static volatile int gMuteReq = -1;                 // -1 none, 0 unmute, 1 mute: set by the touch UI, sent by the BLE task
static volatile bool gBtnVisible = false, gBtnMuted = false;
static char gRespTxt[24] = "";
static volatile uint32_t gCmdMs = 0, gRespMs = 0;  // when the last command was sent / acknowledged

// ------------------------------------------------------------------ BLE client
#if !DEMO_MODE

static NimBLEAddress* gFoundAddr = nullptr;
static volatile bool gCmdReq = false;    // "!cmd <text>": write <text> to the detector's command characteristic
static char gCmdTxt[64];
static volatile bool gSetReq = false;    // "!settings": hex dump of Settings1/2 + 0x2901 names, for diffing menu changes
static volatile bool gScanReq = false;   // "!scan" on USB: one scan while linked, to list nearby detectors
static std::string gDetName, gDetMfg;   // name / manufacturer data of the real detector, copied by the relay
// The saved detector (flash, "r8relay" addr/atype; set on the first link or with "!det <addr>"). Once one is saved
// the display stays with it: a scan only matches that address, never another Uniden that happens to be nearby
// (it used to fall back to the R4W, save it and advertise as "R4W@Display" while the R8W was busy).
static std::string gSavedAddr;
static uint8_t gSavedType = 0;

static bool nameMatches(const std::string& n) {
  std::string l;
  for (size_t i = 0; i < n.size(); i++) l.push_back((char)tolower((unsigned char)n[i]));
  if (l.find("display") != std::string::npos) return false;   // another display's relay (or our own), not a detector
  if (l.find("r8") != std::string::npos || l.find("uniden") != std::string::npos) return true;   // R8, R8W
  return l.compare(0, 2, "r4") == 0 || l.compare(0, 2, "r9") == 0;                                // R4, R4W, R9, R9W (name starts with it)
}

class ScanCb : public NimBLEAdvertisedDeviceCallbacks {
  void onResult(NimBLEAdvertisedDevice* d) override {
    std::string addr = d->getAddress().toString();
    std::string name = d->getName();
    Serial.printf("[scan] %s  \"%s\"  rssi %d\n", addr.c_str(), name.c_str(), d->getRSSI());
    if (nameMatches(name)) {     // raw advertisement of every Uniden-looking device, to find a "pairing mode" marker
      const uint8_t* pl = d->getPayload(); size_t pn = d->getPayloadLength();
      char hx[200]; size_t k = 0;
      for (size_t i = 0; i < pn && k + 3 < sizeof hx; i++) k += snprintf(hx + k, sizeof hx - k, "%02x", pl[i]);
      hx[k] = 0;
      Serial.printf("[adv] %s type=%d advtype=%d conn=%d len=%u %s\n", name.c_str(), d->getAddressType(), d->getAdvType(),
                    d->isConnectable(), (unsigned)pn, hx);
    }
    bool match;
    if (R8_ADDRESS[0]) match = strcasecmp(addr.c_str(), R8_ADDRESS) == 0;                // pinned at build time
    else if (!gSavedAddr.empty()) match = strcasecmp(addr.c_str(), gSavedAddr.c_str()) == 0;  // stay with the saved one
    // None saved (first setup, or Menu > Detector > Find): only a detector in BT pairing mode. Its advertisement carries
    // manufacturer data 0x01 in pairing mode and 0x00 otherwise (seen on R8, R8W, R4W), so a detector already paired
    // and switched on nearby (e.g. the R8W) is not picked by mistake.
    else match = nameMatches(name) && d->haveManufacturerData() && d->getManufacturerData() == std::string("\x01", 1);
    if (match && !gFoundAddr) {
      gFoundAddr = new NimBLEAddress(d->getAddress());
      gDetName = name;
      gDetMfg = d->haveManufacturerData() ? d->getManufacturerData() : std::string();
      NimBLEDevice::getScan()->stop();
    }
  }
};

class ClientCb : public NimBLEClientCallbacks {
  void onConnect(NimBLEClient*) override { dlog("[ble] connected"); }
  void onDisconnect(NimBLEClient*) override { dlog("[ble] detector link lost (phones:%d)", (int)gPhone); }
};

static void handleTelemetry(const std::string& s, bool fromNotify) {
  r8::Telemetry t;
  bool ok = r8::parseTelemetry(s, t);
  static uint32_t n = 0;
  n++;
  if (n <= 5 || n % 30 == 0) Serial.printf("[tel] #%u %s%s\n", (unsigned)n, ok ? "" : "(UNPARSED) ", s.c_str());
  Guard gd;
  strlcpy(g.lastRaw, s.c_str(), sizeof g.lastRaw);
  if (fromNotify) g.notifyCount++;
  if (ok) { g.tel = t; g.telMs = millis(); g.pktOk++; }
  else { g.pktBad++; dg::C.telBad++; dg::raw('T', s); if (dg::C.telBad <= 5) dlog("[tel] unparsed: %.40s", s.c_str()); }
  if (n <= 3 || n % 200 == 0) dg::raw('T', s);
}

static void handleAlerts(const std::string& s, bool fromNotify) {
  static std::string lastLogged;
  if (s != lastLogged) {
    lastLogged = s;
    dg::raw('A', s);
    Serial.printf("[alert] %s%s\n", fromNotify ? "" : "(read) ", s.c_str());
  }
  r8::AlertSnapshot a;
  if (!r8::parseAlerts(s, a)) {
    // An unreadable slot is NOT "all clear". Show what we could read plus a generic ALERT for the rest; if
    // nothing in the packet looks active, keep the previous state.
    dg::C.alertBad++; dlog("[alert] unparsed: %.44s", s.c_str());
    if (!r8::hasActiveSlot(s) && a.alerts.empty()) {
      Serial.println("[alert] unreadable packet, keeping previous state");
      return;
    }
    r8::Alert x; x.band = "ALERT"; x.strength = 1; x.dir = 'N';
    a.alerts.push_back(x);
    Serial.println("[alert] unreadable slot: showing generic ALERT");
  }
  Guard gd;
  g.alerts = a;
}

#if RELAY
static void relayPush(int idx, const uint8_t* d, size_t n);
#endif
static void onTelemetry(NimBLERemoteCharacteristic*, uint8_t* data, size_t len, bool) {
  handleTelemetry(std::string((const char*)data, len), true);
#if RELAY
  relayPush(0, data, len);
#endif
}

static void onAlerts(NimBLERemoteCharacteristic*, uint8_t* data, size_t len, bool) {
  handleAlerts(std::string((const char*)data, len), true);
#if RELAY
  relayPush(1, data, len);
#endif
}

static void setLink(bool up) {
  Guard gd;
  g.connected = up;
  if (!up) {
    g.alerts = r8::AlertSnapshot();   // never leave a stale alert on screen after a drop
    g.telMs = 0;
    g.pktOk = g.pktBad = g.notifyCount = 0;
    g.lastRaw[0] = 0;
  }
}

// ------------------------------------------------------------------ relay (BLE peripheral copy of the detector)
#if RELAY
struct RelayChar {
  const char* uuid;
  bool cmdSvc;              // lives in the command service (else the data service)
  uint32_t props;
  NimBLEUUID id;
  NimBLECharacteristic* srv;
  NimBLERemoteCharacteristic* rem;
};
enum { RC_TEL, RC_ALERT, RC_POI, RC_SET1, RC_SET2, RC_CMD, RC_RESP, RC_COUNT };
// Every relay characteristic needs an encrypted link (READ_ENC / WRITE_ENC); encryption is only possible with a bond, and
// new bonds only during pairing mode (relay_gate.c). Their CCCDs are protected the same way in relayInit().
#define RP_DATA (NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::READ_ENC | NIMBLE_PROPERTY::WRITE_NR | NIMBLE_PROPERTY::WRITE_ENC | NIMBLE_PROPERTY::NOTIFY)
static RelayChar rc[RC_COUNT] = {
  {"6c290d2e-1c03-aca1-ab48-a9b908bae79e", false, RP_DATA, NimBLEUUID(), nullptr, nullptr},
  {"6eb675ab-8bd1-1b9a-7444-621e52ec6823", false, RP_DATA, NimBLEUUID(), nullptr, nullptr},
  {"15005991-b131-3396-014c-664c9867b917", false, RP_DATA, NimBLEUUID(), nullptr, nullptr},
  {"2d86686a-53dc-25b3-0c4a-f0e10c8dee20", false, RP_DATA, NimBLEUUID(), nullptr, nullptr},
  {"5a87b4ef-3bfa-76a8-e642-92933c31434f", false, RP_DATA, NimBLEUUID(), nullptr, nullptr},
  {"2c86686a-53dc-25b3-0c4a-f0e10c8dee20", true,  NIMBLE_PROPERTY::WRITE_NR | NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC, NimBLEUUID(), nullptr, nullptr},
  {"5987b4ef-3bfa-76a8-e642-92933c31434f", true,  NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::READ_ENC | NIMBLE_PROPERTY::NOTIFY,       NimBLEUUID(), nullptr, nullptr},
};
static const char* kCmdSvcUuid = "1842467c-7cbc-11e9-8f9e-2a86e4085a59";
static const uint16_t kDevInfoUuid[4] = {0x2A24, 0x2A26, 0x2A28, 0x2A29};   // model, firmware, software, manufacturer
static NimBLECharacteristic* gDevInfo[4];
static NimBLEServer* gSrv = nullptr;
static bool gAdv = false;

struct WriteMsg { uint8_t idx, len; uint8_t data[244]; };
static QueueHandle_t gWriteQ = nullptr;
static std::string gCache[RC_COUNT];            // the detector's current values; handed out per read (authorized links only)
static SemaphoreHandle_t gCacheLock = nullptr;
static void cacheSet(int i, const uint8_t* d, size_t n) {
  if (gCacheLock) xSemaphoreTake(gCacheLock, portMAX_DELAY);
  gCache[i].assign((const char*)d, n);
  if (gCacheLock) xSemaphoreGive(gCacheLock);
}
static std::string cacheGet(int i) {
  if (gCacheLock) xSemaphoreTake(gCacheLock, portMAX_DELAY);
  std::string v = gCache[i];
  if (gCacheLock) xSemaphoreGive(gCacheLock);
  return v;
}

// ---- phone links: who may get data
// A phone link is "authorized" once it is encrypted with a bond that existed before (a paired phone reconnecting) or
// that was made during pairing mode. Only authorized links get notifications, reads and writes. Any other link is
// disconnected: right away when it bonds outside pairing mode, otherwise after UNAUTH_GRACE_MS (time for a bonded phone
// to switch on encryption), and when pairing mode closes.
extern "C" {
void relay_gate_set_callbacks(int (*allow)(uint16_t), void (*rejected)(uint16_t));
int relay_gate_install(uint16_t conn_handle);
int relay_gate_protect_cccd(uint16_t val_handle);
}
static const uint32_t UNAUTH_GRACE_MS = 10000;
struct PhoneLink { bool used, auth; uint16_t h; uint32_t since, kickAt; uint8_t sub; ble_addr_t id; };
static PhoneLink gLinks[CONFIG_BT_NIMBLE_MAX_CONNECTIONS];
static portMUX_TYPE gLinkMux = portMUX_INITIALIZER_UNLOCKED;
static const int MAX_BONDS_LIST = CONFIG_BT_NIMBLE_MAX_BONDS;
static ble_addr_t gKnown[MAX_BONDS_LIST];      // bonds that existed before this connection (reconnects are fine)
static int gKnownN = 0;
static std::string gDetBonds;                   // detector addresses ("a,b,"), never evicted or forgotten (flash "r8relay"/"dets")

static std::string addrStr(const ble_addr_t& a) { return NimBLEAddress(a).toString(); }
static bool isDetectorAddr(const ble_addr_t& a) {
  std::string s = addrStr(a);
  if (!gSavedAddr.empty() && strcasecmp(s.c_str(), gSavedAddr.c_str()) == 0) return true;
  return gDetBonds.find(s + ",") != std::string::npos;
}
static void detBondRemember(const std::string& addr) {   // the client linked to this detector: protect its bond
  std::string a = addr;
  for (auto& c : a) c = (char)tolower((unsigned char)c);
  if (gDetBonds.find(a + ",") != std::string::npos) return;
  gDetBonds += a + ",";
  Preferences p;
  if (p.begin("r8relay", false)) { p.putString("dets", gDetBonds.c_str()); p.end(); }
}
// Reloads the bond list (call from the BLE host task or before advertising starts) and counts the phone bonds.
static void bondsRefresh() {
  int n = 0;
  ble_addr_t a[MAX_BONDS_LIST];
  if (ble_store_util_bonded_peers(a, &n, MAX_BONDS_LIST) != 0) n = 0;
  int phones = 0;
  for (int i = 0; i < n; i++) if (!isDetectorAddr(a[i])) phones++;
  memcpy(gKnown, a, sizeof(ble_addr_t) * n);
  gKnownN = n;
  gPhoneBonds = phones;
}
static bool wasKnown(const ble_addr_t& a) {
  for (int i = 0; i < gKnownN; i++) if (ble_addr_cmp(&gKnown[i], &a) == 0) return true;
  return false;
}
static PhoneLink* linkFind(uint16_t h) {
  for (auto& l : gLinks) if (l.used && l.h == h) return &l;
  return nullptr;
}
static bool linkAuthorized(uint16_t h) {
  portENTER_CRITICAL(&gLinkMux);
  PhoneLink* l = linkFind(h);
  bool ok = l && l->auth;
  portEXIT_CRITICAL(&gLinkMux);
  return ok;
}
static int countAuth() { int n = 0; for (auto& l : gLinks) if (l.used && l.auth) n++; return n; }
// Pairing Request gate (relay_gate.c): new bonds only in pairing mode.
static int gateAllow(uint16_t) { return pairingActive() ? 1 : 0; }
static void gateRejected(uint16_t h) {
  portENTER_CRITICAL(&gLinkMux);
  PhoneLink* l = linkFind(h);
  if (l) l->kickAt = millis() + 600;               // let "pairing not supported" go out, then drop the link
  portEXIT_CRITICAL(&gLinkMux);
  dg::C.pairFail++;
  dlog("[relay] pairing refused: display not in pairing mode");
}
// Too many phones: the oldest phone bond goes (never a detector's, never the phone that just paired).
static void enforcePhoneLimit(const ble_addr_t* keep) {
  int n = 0;
  ble_addr_t a[MAX_BONDS_LIST];
  if (ble_store_util_bonded_peers(a, &n, MAX_BONDS_LIST) != 0) return;
  int phones = 0;
  for (int i = 0; i < n; i++) if (!isDetectorAddr(a[i])) phones++;
  for (int i = 0; i < n && phones > MAX_PHONE_BONDS; i++) {
    if (isDetectorAddr(a[i]) || (keep && ble_addr_cmp(&a[i], keep) == 0)) continue;
    dlog("[relay] phone limit %d: forgetting oldest phone %s", MAX_PHONE_BONDS, addrStr(a[i]).c_str());
    ble_gap_unpair(&a[i]);
    phones--;
  }
}
// NimBLE asks for room when the bond store is full (default: delete the oldest bond, which could be the detector's).
static int storeStatusCb(struct ble_store_status_event* ev, void*) {
  int n = 0;
  ble_addr_t a[MAX_BONDS_LIST];
  if (ble_store_util_bonded_peers(a, &n, MAX_BONDS_LIST) == 0) {
    for (int i = 0; i < n; i++) {
      if (isDetectorAddr(a[i])) continue;
      bool connected = false;
      for (auto& l : gLinks) if (l.used && ble_addr_cmp(&l.id, &a[i]) == 0) connected = true;
      if (connected) continue;
      dlog("[relay] bond store full (event %d): forgetting oldest phone %s", ev ? ev->event_code : -1, addrStr(a[i]).c_str());
      return ble_gap_unpair(&a[i]);
    }
  }
  dlog("[relay] bond store full and no phone bond to remove: refused");
  return BLE_HS_ESTORE_CAP;
}

class SrvCb : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer* s, ble_gap_conn_desc* d) override {
    portENTER_CRITICAL(&gLinkMux);
    for (auto& l : gLinks) if (!l.used) { l = PhoneLink(); l.used = true; l.h = d->conn_handle; l.since = millis(); l.id = d->peer_id_addr; break; }
    portEXIT_CRITICAL(&gLinkMux);
    relay_gate_install(d->conn_handle);
    dg::C.phoneConnects++; dg::phoneUpMs = millis();
    dlog("[relay] phone link %u up (%s), waiting for encryption; pairing %s", d->conn_handle,
         wasKnown(d->peer_id_addr) ? "bonded" : "not bonded yet", pairingActive() ? "OPEN" : "closed");
    if (gAdv && s->getConnectedCount() < CONFIG_BT_NIMBLE_MAX_CONNECTIONS - 1) NimBLEDevice::getAdvertising()->start();
  }
  void onDisconnect(NimBLEServer*, ble_gap_conn_desc* d) override {
    bool wasAuth = false;
    portENTER_CRITICAL(&gLinkMux);
    PhoneLink* l = linkFind(d->conn_handle);
    if (l) { wasAuth = l->auth; l->used = false; }
    gPhone = countAuth();
    portEXIT_CRITICAL(&gLinkMux);
    if (wasAuth) dg::C.phoneDrops++;
    dlog("[relay] phone link %u closed after %us (%s; detector %s)", d->conn_handle, (unsigned)((millis() - dg::phoneUpMs) / 1000),
         wasAuth ? "paired phone" : "never authorized", g.connected ? "up" : "down");
    if (gAdv) NimBLEDevice::getAdvertising()->start();   // let it (or another phone) reconnect
  }
  void onAuthenticationComplete(ble_gap_conn_desc* d) override {
    const bool enc = d->sec_state.encrypted, bonded = d->sec_state.bonded;
    const bool known = wasKnown(d->peer_id_addr);
    bool ok = false, newBond = false;
    if (isDetectorAddr(d->peer_id_addr)) ok = false;                         // a "phone" claiming a detector's address
    else if (enc && bonded && known) ok = true;                             // a paired phone reconnecting
    else if (enc && bonded && pairingActive()) ok = newBond = true;         // pairing mode: new phone
    portENTER_CRITICAL(&gLinkMux);
    PhoneLink* l = linkFind(d->conn_handle);
    if (l) { l->id = d->peer_id_addr; l->auth = ok; if (!ok) l->kickAt = millis(); }
    gPhone = countAuth();
    portEXIT_CRITICAL(&gLinkMux);
    if (ok) {
      dlog("[relay] phone %s %s: link %u encrypted, serving data", addrStr(d->peer_id_addr).c_str(), newBond ? "PAIRED" : "reconnected", d->conn_handle);
      if (newBond) {
        enforcePhoneLimit(&d->peer_id_addr);
        bondsRefresh();
        pairingClose("phone paired");
      }
    } else {
      dlog("[relay] link %u refused (encrypted=%d bonded=%d known=%d pairing=%s)", d->conn_handle, enc, bonded, known, pairingActive() ? "open" : "closed");
      if (bonded && !known) { ble_store_util_delete_peer(&d->peer_id_addr); }   // a bond made outside pairing mode: drop it
    }
  }
};
class WriteCb : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* c, ble_gap_conn_desc* d) override {
    if (!linkAuthorized(d->conn_handle)) { dlog("[relay] write from unpaired link %u dropped", d->conn_handle); return; }
    for (int i = 0; i < RC_COUNT; i++) if (rc[i].srv == c) {
      std::string v = c->getValue();
      WriteMsg m; m.idx = (uint8_t)i; m.len = (uint8_t)(v.size() > sizeof m.data ? sizeof m.data : v.size());
      memcpy(m.data, v.data(), m.len);
      if (gWriteQ) xQueueSend(gWriteQ, &m, 0);
      return;
    }
  }
  // Reads only ever return data to an authorized link (encryption is required anyway; this is the second check).
  void onRead(NimBLECharacteristic* c, ble_gap_conn_desc* d) override {
    for (int i = 0; i < RC_COUNT; i++) if (rc[i].srv == c) {
      std::string v;
      if (linkAuthorized(d->conn_handle)) v = cacheGet(i);
      c->setValue(v);
      return;
    }
  }
  void onSubscribe(NimBLECharacteristic* c, ble_gap_conn_desc* d, uint16_t sub) override {
    for (int i = 0; i < RC_COUNT; i++) if (rc[i].srv == c) {
      portENTER_CRITICAL(&gLinkMux);
      PhoneLink* l = linkFind(d->conn_handle);
      if (l) l->sub = sub ? (uint8_t)(l->sub | (1u << i)) : (uint8_t)(l->sub & ~(1u << i));
      portEXIT_CRITICAL(&gLinkMux);
      return;
    }
  }
};
static SrvCb srvCb;
static WriteCb writeCb;

// The detector's identity is remembered in flash, so after a power-up the relay can start advertising at once
// (before the detector is even found) and the CYD can connect straight to the detector without scanning.
static std::string gDevInfoVal[4];
static std::string gAdvSig;

static void identLoad() {
  Preferences p;
  if (!p.begin("r8relay", false)) return;
  gDetName = p.getString("name", "").c_str();
  gSavedAddr = p.getString("addr", "").c_str();
  gSavedType = p.getUChar("atype", 0);
  char k[4] = "di0";
  for (int i = 0; i < 4; i++) { k[2] = (char)('0' + i); gDevInfoVal[i] = p.getString(k, "").c_str(); }
  uint8_t m[32];
  size_t n = p.getBytes("mfg", m, sizeof m);
  gDetMfg.assign((const char*)m, n > sizeof m ? 0 : n);
  p.end();
  // A detector pinned at build time wins over the one remembered in flash.
  if (R8_ADDRESS[0] && strcasecmp(gSavedAddr.c_str(), R8_ADDRESS) != 0) { gSavedAddr.clear(); gDetName.clear(); gDetMfg.clear(); }
}
static void identSave(const std::string& addr, uint8_t type) {
  Preferences p;
  if (!p.begin("r8relay", false)) return;
  if (p.getString("name", "") != gDetName.c_str()) p.putString("name", gDetName.c_str());
  if (p.getString("addr", "") != addr.c_str()) p.putString("addr", addr.c_str());
  if (p.getUChar("atype", 255) != type) p.putUChar("atype", type);
  char k[4] = "di0";
  for (int i = 0; i < 4; i++) {
    k[2] = (char)('0' + i);
    if (!gDevInfoVal[i].empty() && p.getString(k, "") != gDevInfoVal[i].c_str()) p.putString(k, gDevInfoVal[i].c_str());
  }
  if (gDetMfg.size() <= 32 && !gDetMfg.empty()) p.putBytes("mfg", gDetMfg.data(), gDetMfg.size());
  p.end();
  gSavedAddr = addr; gSavedType = type;
}

// The display advertises as "<model>@Display" (e.g. "R8W@Display"): different from the real detector ("R8W@xx"), so the
// phone can still connect straight to the detector, but R/Tach only lists names whose part before '@' is a model it
// knows, so the model has to stay in front.
#ifndef RELAY_NAME
#define RELAY_NAME "Display"
#endif
static std::string relayName() {
  std::string model = gDetName.substr(0, gDetName.find('@'));
  return model.empty() ? std::string("Uniden ") + RELAY_NAME : model + "@" + RELAY_NAME;
}

static void relayAdvStart() {
  std::string sig = gDetName + "|" + gDetMfg;
  if (gAdv && sig == gAdvSig) return;      // already advertising the same identity
  gAdvSig = sig;
  NimBLEDevice::setDeviceName(relayName());
  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  adv->stop();
  NimBLEAdvertisementData ad, sr;
  ad.setFlags(BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP);
  if (!gDetMfg.empty() && gDetMfg.size() <= 24) ad.setManufacturerData(gDetMfg);
  sr.setName(relayName());
  adv->setAdvertisementData(ad);
  adv->setScanResponseData(sr);
  gAdv = adv->start();
  dlog("[relay] advertising as %.24s: %s", relayName().c_str(), gAdv ? "ok" : "FAIL");
}

static void relayInit() {
  gWriteQ = xQueueCreate(8, sizeof(WriteMsg));
  gCacheLock = xSemaphoreCreateMutex();
  gSrv = NimBLEDevice::createServer();
  gSrv->setCallbacks(&srvCb);
  NimBLEService* data = gSrv->createService(NimBLEUUID(r8::UUID_DATA_SERVICE));
  NimBLEService* cmd = gSrv->createService(NimBLEUUID(kCmdSvcUuid));
  NimBLEService* di = gSrv->createService(NimBLEUUID((uint16_t)0x180A));
  for (int i = 0; i < RC_COUNT; i++) {
    rc[i].id = NimBLEUUID(rc[i].uuid);
    rc[i].srv = (rc[i].cmdSvc ? cmd : data)->createCharacteristic(rc[i].id, rc[i].props);
    rc[i].srv->setCallbacks(&writeCb);
  }
  for (int i = 0; i < 4; i++) {
    gDevInfo[i] = di->createCharacteristic(NimBLEUUID(kDevInfoUuid[i]), NIMBLE_PROPERTY::READ);
    gDevInfo[i]->setValue("Uniden");
  }
  data->start(); cmd->start(); di->start();
  gSrv->start();
  int prot = 0;                                   // CCCDs of the notifying characteristics: encrypted links only
  for (int i = 0; i < RC_COUNT; i++)
    if (rc[i].props & NIMBLE_PROPERTY::NOTIFY) prot += relay_gate_protect_cccd(rc[i].srv->getHandle()) == 0;
  relay_gate_set_callbacks(gateAllow, gateRejected);
  ble_hs_cfg.store_status_cb = storeStatusCb;      // a full bond store never evicts a detector
  identLoad();
  bool detsKnown = false;
  {
    Preferences p;
    if (p.begin("r8relay", true)) { detsKnown = p.isKey("dets"); gDetBonds = p.getString("dets", "").c_str(); p.end(); }
  }
  if (!gSavedAddr.empty()) detBondRemember(gSavedAddr);
  if (!detsKnown) {                               // first start with this firmware: keep every detector bond made before it
    int n = 0;                                    // (Uniden detectors use static addresses starting e0:00:00:00)
    ble_addr_t a[MAX_BONDS_LIST];
    if (ble_store_util_bonded_peers(a, &n, MAX_BONDS_LIST) == 0)
      for (int i = 0; i < n; i++) if (addrStr(a[i]).compare(0, 12, "e0:00:00:00:") == 0) detBondRemember(addrStr(a[i]));
  }
  bondsRefresh();
  dlog("[relay] security: bonded+encrypted only, %d CCCDs protected; bonds: %d phone, %d total", prot, (int)gPhoneBonds, gKnownN);
  if (gPhoneBonds == 0) pairingOpen(PAIR_BOOT_MS, "no phone paired yet");
  for (int i = 0; i < 4; i++) if (!gDevInfoVal[i].empty()) gDevInfo[i]->setValue(gDevInfoVal[i]);
  if (!gDetName.empty()) relayAdvStart();   // known detector: be visible to the phone straight away
}

static void relayStop() {
  gAdv = false;
  NimBLEDevice::getAdvertising()->stop();
  if (gSrv) { std::vector<uint16_t> ids = gSrv->getPeerDevices(); for (uint16_t id : ids) gSrv->disconnect(id); }
}

// Detector link lost: drop the phones (so the app shows "not connected" instead of stale alerts) and clear cached
// values, but keep advertising so the phone reconnects to the CYD by itself.
static void relayLinkDown() {
  // Nothing queued for the old link may go out when the detector comes back (a lockout stored at the wrong place).
  if (gWriteQ) xQueueReset(gWriteQ);
  gCmdReq = false; gMuteReq = -1;
  for (int i = 0; i < RC_COUNT; i++) { rc[i].rem = nullptr; if (rc[i].srv && rc[i].props & NIMBLE_PROPERTY::READ) { rc[i].srv->setValue(""); cacheSet(i, nullptr, 0); } }
  if (gSrv && gPhone > 0) { std::vector<uint16_t> ids = gSrv->getPeerDevices(); for (uint16_t id : ids) gSrv->disconnect(id); }
}

// Detector -> phone: cache the value (reads hand it out to authorized links) and notify the authorized phones.
static void relayPush(int idx, const uint8_t* d, size_t n) {
  if (!rc[idx].srv) return;
  cacheSet(idx, d, n);
  if (gPhone <= 0 || !gSrv) return;
  // R/Tach writes its CCCDs back to back and Android drops some ("prior command is not finished"), so telemetry is often
  // never subscribed. The real detector evidently notifies anyway, so telemetry and alerts go to every authorized phone
  // whether or not it subscribed; the rest only to authorized phones that subscribed. Unpaired links get nothing.
  uint16_t to[CONFIG_BT_NIMBLE_MAX_CONNECTIONS];
  int nt = 0;
  portENTER_CRITICAL(&gLinkMux);
  for (auto& l : gLinks) if (l.used && l.auth && (idx <= RC_ALERT || (l.sub & (1u << idx)))) to[nt++] = l.h;
  portEXIT_CRITICAL(&gLinkMux);
  for (int k = 0; k < nt; k++) {
    os_mbuf* om = ble_hs_mbuf_from_flat(d, n);
    if (om) ble_gattc_notify_custom(to[k], rc[idx].srv->getHandle(), om);
  }
}
static uint32_t gRefreshAt = 0;   // when to re-read Settings/POI from the detector (0 = not pending)
static void onRelayNotify(NimBLERemoteCharacteristic* r, uint8_t* d, size_t n, bool) {
  if (r->getUUID().equals(rc[RC_RESP].id)) {
    Serial.printf("[resp] %.*s\n", (int)(n > 60 ? 60 : n), (const char*)d);                       // command response, e.g. RDrespACK
    gRespMs = millis();
    char b[24]; size_t k = n < sizeof b - 1 ? n : sizeof b - 1; memcpy(b, d, k); b[k] = 0;
    memcpy(gRespTxt, b, sizeof b);
    dlog("[cmd] response: %.20s", b);
  }
  for (int i = RC_POI; i < RC_COUNT; i++) if (r->getUUID().equals(rc[i].id)) {
    // R/Tach crashes on a settings value shorter than the full table,
    // seen after a laser alert. Never pass a short settings notification on: log it and re-read the full value.
    if ((i == RC_SET1 || i == RC_SET2) && n < 100) {
      char hx[40]; size_t k = 0;
      for (size_t j = 0; j < n && k + 3 < sizeof hx; j++) k += snprintf(hx + k, sizeof hx - k, "%02x", d[j]);
      hx[k] = 0;
      dlog("[relay] short SET%d notify (%uB %s) held back", i == RC_SET1 ? 1 : 2, (unsigned)n, hx);
      gRefreshAt = millis() + 300;
      return;
    }
    relayPush(i, d, n); return;
  }
}

// Phone -> detector (queued by the server callback, sent from the BLE task).
static std::string gStaticVal[RC_COUNT];
static void relayLogBytes(const char* tag, int idx, const uint8_t* d, size_t n) {
  static const char* const nm[] = {"TEL", "ALERT", "POI", "SET1", "SET2", "CMD", "RESP"};
  char ln[80]; int k = snprintf(ln, sizeof ln, "%s %s len=%u ", tag, idx < RC_COUNT ? nm[idx] : "?", (unsigned)n);
  for (size_t i = 0; i < n && k < 74; i++) ln[k++] = (d[i] >= 32 && d[i] < 127) ? (char)d[i] : '.';
  ln[k] = 0; Serial.println(ln);
  for (size_t j = 0; j < n; j += 16) {
    k = snprintf(ln, sizeof ln, "%s   %03u:", tag, (unsigned)j);
    for (size_t b = j; b < n && b < j + 16; b++) k += snprintf(ln + k, sizeof ln - k, "%02x", d[b]);
    for (int w = 0; w < 40 && Serial.availableForWrite() < 64; w++) vTaskDelay(pdMS_TO_TICKS(5));
    Serial.println(ln);
  }
}
// Settings1 -> the parsed display settings the UI follows (colours, left box, idle display, speed unit).
// The last Settings1 read is kept in flash ("r8cyd"/"set1") so the next power-up shows the detector's look at once.
static void publishSettings(const std::string& v, bool save = true) {
  r8::DetSettings d = r8::parseSettings1(v);
  if (!d.valid) return;
  { Guard gd; g.det = d; g.detSeq++; }
  if (save && v.size() <= 256) {
    Preferences p;
    if (p.begin("r8cyd", false)) {
      uint8_t old[256];
      size_t n = p.getBytes("set1", old, sizeof old);
      if (n != v.size() || memcmp(old, v.data(), n)) p.putBytes("set1", v.data(), v.size());
      p.end();
    }
  }
  dlog("[set] frame=%s idle=%s scan=%s left=%s %s %s", r8::BG_NAMES[d.bgColor], r8::DISPMODE_NAMES[d.displayMode],
       d.scanIcon ? "on" : "off", r8::LEFT_NAMES[d.leftDisplay], d.kmh ? "kmh" : "mph", r8::CITY_NAMES[d.cityMode]);
}
// POI and settings never notify, so the phone would read stale/empty copies. Re-read them from the detector on link-up
// and after each forwarded write, and print what changed (this is how the settings map is learnt).
static void relayRefreshStatic(bool showDiff, bool set1Only = false) {
  for (int i = RC_POI; i <= RC_SET2; i++) {
    if (set1Only && i != RC_SET1) continue;
    if (!rc[i].rem || !rc[i].rem->canRead() || !rc[i].srv) continue;
    std::string v = rc[i].rem->readValue();
    if (v.empty()) continue;
    if (showDiff && !gStaticVal[i].empty() && v != gStaticVal[i]) {
      const std::string& o = gStaticVal[i];
      for (size_t b = 0; b < v.size() || b < o.size(); b++) {
        int ov = b < o.size() ? (uint8_t)o[b] : -1, nv = b < v.size() ? (uint8_t)v[b] : -1;
        if (ov != nv) Serial.printf("[chg] %s byte %u: %02x -> %02x\n", i == RC_SET1 ? "SET1" : i == RC_SET2 ? "SET2" : "POI", (unsigned)b, ov & 0xff, nv & 0xff);
      }
    }
    if (v == gStaticVal[i]) continue;                 // unchanged: no NVS write (this also runs every 20 s)
    if (i == RC_SET1) publishSettings(v);
    gStaticVal[i] = v;
    rc[i].srv->setValue((const uint8_t*)v.data(), v.size());
    cacheSet(i, (const uint8_t*)v.data(), v.size());
  }
}
static void relayServiceWrites() {
#if MUTE_BUTTON
  if (gMuteReq >= 0) {
    int on = gMuteReq; gMuteReq = -1;
    if (rc[RC_CMD].rem) {
      const char* c = on ? "BTreqMUTE:1" : "BTreqMUTE:0";
      rc[RC_CMD].rem->writeValue((const uint8_t*)c, strlen(c), false);
      gCmdMs = millis();
      dlog("[cmd] sent %s", c);
    } else {
      dlog("[cmd] no command characteristic");
    }
  }
#endif
#if RELAY_FORWARD_WRITES
  WriteMsg m;
  while (gWriteQ && xQueueReceive(gWriteQ, &m, 0) == pdTRUE) {
    relayLogBytes("[wr]", m.idx, m.data, m.len);                   // every phone write, in full, for learning the protocol
    if (m.idx < RC_COUNT && rc[m.idx].rem) { rc[m.idx].rem->writeValue(m.data, m.len, false); dg::C.writesFwd++; gRefreshAt = millis() + 600; }
    else dlog("[relay] write %d dropped (no detector)", m.idx);
  }
  // The detector doesn't announce changes made in its own menu, so re-read its settings every 2 s (colors, display
  // mode, ...). Only changes are applied.
  { static uint32_t tPer = 0;      // Settings1 only, every 2 s (one short read): menu changes show within ~2 s
    if (rc[RC_SET1].rem && millis() - tPer > 2000) { tPer = millis(); if (!gRefreshAt) relayRefreshStatic(true, true); } }
  if (gRefreshAt && (int32_t)(millis() - gRefreshAt) >= 0) { gRefreshAt = 0; relayRefreshStatic(true); }
#endif
}

// After connecting to the detector: look up its characteristics, subscribe to the extra ones, copy device info.
static void relayLinkUp(NimBLEClient* cl, NimBLERemoteService* dataSvc) {
  NimBLERemoteService* cmdSvc = cl->getService(NimBLEUUID(kCmdSvcUuid));
  for (int i = 0; i < RC_COUNT; i++) {
    NimBLERemoteService* s = rc[i].cmdSvc ? cmdSvc : dataSvc;
    rc[i].rem = s ? s->getCharacteristic(rc[i].id) : nullptr;
  }
  for (int i = RC_POI; i < RC_COUNT; i++) {
    if (i == RC_CMD) continue;
    if (rc[i].rem && rc[i].rem->canNotify()) rc[i].rem->subscribe(true, onRelayNotify);
  }
  NimBLERemoteService* di = cl->getService(NimBLEUUID((uint16_t)0x180A));
  for (int i = 0; i < 4 && di; i++) {
    NimBLERemoteCharacteristic* c = di->getCharacteristic(NimBLEUUID(kDevInfoUuid[i]));
    if (c && c->canRead()) { std::string v = c->readValue(); if (!v.empty()) { gDevInfo[i]->setValue(v); gDevInfoVal[i] = v; } }
  }
  // Detector chosen by address ("!det") or found without a scan has no saved name: take the model from the firmware /
  // software revision strings ("R8W/NA/NA/..." -> "R8W"; the Model Number characteristic only says "WBM0...") so the
  // relay still advertises "<model>@Display", the form R/Tach lists.
  if (gDetName.empty() || !(gDetName[0] == 'R' && gDetName.size() > 1 && isdigit((unsigned char)gDetName[1]))) {
    for (int k = 1; k <= 2; k++) {
      std::string mdl = gDevInfoVal[k].substr(0, gDevInfoVal[k].find_first_of("/@ "));
      if (mdl.size() >= 2 && mdl.size() <= 6 && mdl[0] == 'R' && isdigit((unsigned char)mdl[1])) {
        if (mdl != gDetName) dlog("[relay] detector model from firmware revision: %s", mdl.c_str());
        gDetName = mdl;
        break;
      }
    }
  }
  {
    std::string mdl = gDetName.substr(0, gDetName.find('@'));
    if (mdl.size() < sizeof gModelTxt) strlcpy(gModelTxt, mdl.c_str(), sizeof gModelTxt);
  }
  relayRefreshStatic(false);
  dlog("[relay] cmd=%d resp=%d set1=%d", rc[RC_CMD].rem != nullptr, rc[RC_RESP].rem != nullptr, rc[RC_SET1].rem != nullptr);
  identSave(cl->getPeerAddress().toString(), cl->getPeerAddress().getType());
  detBondRemember(cl->getPeerAddress().toString());   // a detector's bond is never evicted or forgotten
  relayAdvStart();
}

// Called from loop(): pairing-mode timeout, "Forget phones", and dropping links that never became authorized.
static void relayPoll() {
  static uint32_t last = 0;
  if (millis() - last < 200) return;
  last = millis();
  if (gPairOn && !pairingActive()) pairingClose("timed out");
  if (gFindDetReq) {
    // Forget which detector to use (its bond is kept, so switching back is quick) and restart: with nothing saved, the
    // scan links to the first Uniden detector it finds. A detector the display has never paired with must be in BT
    // pairing mode for the first link.
    gFindDetReq = false;
    Preferences p;
    if (p.begin("r8relay", false)) { p.remove("addr"); p.remove("atype"); p.remove("name"); p.end(); }
    dlog("[ble] saved detector cleared: restarting to find a detector");
    delay(150);
    ESP.restart();
  }
  if (gForgetReq) {
    gForgetReq = false;
    int n = 0, gone = 0;
    ble_addr_t a[MAX_BONDS_LIST];
    if (ble_store_util_bonded_peers(a, &n, MAX_BONDS_LIST) == 0)
      for (int i = 0; i < n; i++) if (!isDetectorAddr(a[i])) { ble_gap_unpair(&a[i]); gone++; }   // also drops its link
    bondsRefresh();
    dlog("[relay] forgot %d phone(s); %d bond(s) kept (detector)", gone, gKnownN);
  }
  uint16_t kick[CONFIG_BT_NIMBLE_MAX_CONNECTIONS];
  int nk = 0;
  const bool open = pairingActive();
  portENTER_CRITICAL(&gLinkMux);
  for (auto& l : gLinks) {
    if (!l.used || l.auth) continue;
    const bool late = !open && millis() - l.since > UNAUTH_GRACE_MS;
    const bool kicked = l.kickAt && (int32_t)(millis() - l.kickAt) >= 0;
    if ((late || kicked) && nk < CONFIG_BT_NIMBLE_MAX_CONNECTIONS) { kick[nk++] = l.h; l.kickAt = millis() + 3000; l.since = millis(); }
  }
  portEXIT_CRITICAL(&gLinkMux);
  for (int k = 0; k < nk; k++) {
    dlog("[relay] dropping link %u: not a paired phone", kick[k]);
    ble_gap_terminate(kick[k], BLE_ERR_AUTH_FAIL);
  }
}
static void relayPrintBonds() {
  int n = 0;
  ble_addr_t a[MAX_BONDS_LIST];
  if (ble_store_util_bonded_peers(a, &n, MAX_BONDS_LIST) != 0) n = 0;
  Serial.printf("@BONDS %d (max %d) phones %d pairing %s %ds\n", n, MAX_BONDS_LIST, (int)gPhoneBonds, pairingActive() ? "open" : "closed", pairingSecsLeft());
  for (int i = 0; i < n; i++) Serial.printf("@BOND %s type %d %s\n", addrStr(a[i]).c_str(), a[i].type, isDetectorAddr(a[i]) ? "detector" : "phone");
  portENTER_CRITICAL(&gLinkMux);
  PhoneLink ls[CONFIG_BT_NIMBLE_MAX_CONNECTIONS];
  memcpy(ls, gLinks, sizeof ls);
  portEXIT_CRITICAL(&gLinkMux);
  for (auto& l : ls) if (l.used) Serial.printf("@LINK %u %s auth=%d up %lus\n", l.h, addrStr(l.id).c_str(), l.auth, (unsigned long)((millis() - l.since) / 1000));
}
#endif  // RELAY

static void bleTask(void*) {
  static ScanCb scanCb;
  static ClientCb clientCb;
  NimBLEDevice::init("r8-cyd");
  NimBLEDevice::setPower(ESP_PWR_LVL_P9);
  NimBLEDevice::setSecurityAuth(true, false, true);          // bonding, no MITM, secure connections
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT); // "just works" pairing
  NimBLEScan* scan = NimBLEDevice::getScan();
  scan->setAdvertisedDeviceCallbacks(&scanCb, false);
  scan->setActiveScan(true);
  scan->setInterval(97);
  scan->setWindow(37);
#if RELAY
  relayInit();
#endif

  for (;;) {
    setLink(false);
    delete gFoundAddr;
    gFoundAddr = nullptr;
    if (!gLinkEnabled) {                                                // link switched off in the menu
#if RELAY
      if (gAdv || gPhone > 0) relayStop();
#endif
      vTaskDelay(pdMS_TO_TICKS(300)); continue;
    }
#if RELAY
    if (!gAdv && !gDetName.empty()) relayAdvStart();                    // link switched back on
#endif

    static bool useDirect = true;
    static uint32_t waitLogMs = 0, waitSince = 0;
    bool direct = false;
#if RELAY
    if (useDirect && !gSavedAddr.empty()) {          // known detector: connect straight away, no scan
      gFoundAddr = new NimBLEAddress(gSavedAddr, gSavedType);
      direct = true;
      if (!waitSince) dlog("[ble] connecting to saved detector %s", gSavedAddr.c_str());
    }
#endif
    if (!direct) {
      Serial.println("[ble] scanning...");
      scan->start(6, false);            // blocks up to 6 s, or until the callback stops it
      scan->clearResults();
    }
    if (!gFoundAddr) {
      // A saved detector that isn't answering (busy with a phone, switched off, out of range): keep retrying it,
      // never adopt another detector. "!det <addr>" picks a different one.
      if (!gSavedAddr.empty() && (!waitLogMs || millis() - waitLogMs >= 60000)) {
        if (!waitSince) waitSince = millis();
        waitLogMs = millis();
        dlog("[ble] waiting for saved detector %s (%us)", gSavedAddr.c_str(), (unsigned)((millis() - waitSince) / 1000));
      }
      vTaskDelay(pdMS_TO_TICKS(500)); useDirect = true; continue;
    }
    if (!gLinkEnabled) continue;

    NimBLEClient* cl = NimBLEDevice::createClient();
    cl->setClientCallbacks(&clientCb, false);
    cl->setConnectTimeout(direct ? 4 : 8);
    if (!cl->connect(*gFoundAddr)) {
      dg::C.connFail++; dlog("[ble] connect failed (err %d)", cl->getLastError());
      NimBLEDevice::deleteClient(cl);
      if (direct) useDirect = false;                 // next round: scan, in case the address changed
      vTaskDelay(pdMS_TO_TICKS(direct ? 300 : 2000));
      continue;
    }
    useDirect = true;
    waitLogMs = waitSince = 0;
    if (!gLinkEnabled) {                 // switched off while connecting: let go immediately
      cl->disconnect();
      NimBLEDevice::deleteClient(cl);
      continue;
    }

    // Pair/bond first: the detector appears to drop unauthenticated clients and return empty reads.
    dlog("[ble] pairing...");
    bool paired = cl->secureConnection();
    if (!paired) dg::C.pairFail++;
    dlog("[ble] pair: %s (err %d)", paired ? "ok" : "FAILED", paired ? 0 : cl->getLastError());
    static uint32_t pairBackoffMs = 0;
    if (!paired) vTaskDelay(pdMS_TO_TICKS(150));  // let the detector's disconnect land before checking
    if (!paired || !cl->isConnected()) {
      if (cl->isConnected()) cl->disconnect();
      // The R8W answers a refused pairing with SMP "repeated attempts" (err 0x509) if we retry every few seconds, so
      // back off (10 s, doubling, max 60 s). Pairing mode on the detector: MENU > BT Pairing > MENU.
      pairBackoffMs = pairBackoffMs ? (pairBackoffMs * 2 > 60000 ? 60000 : pairBackoffMs * 2) : 10000;
      dlog("[ble] dropped during pairing; retry in %us (is the detector in BT Pairing mode?)", (unsigned)(pairBackoffMs / 1000));
      NimBLEDevice::deleteClient(cl);
      vTaskDelay(pdMS_TO_TICKS(pairBackoffMs));
      continue;
    }
    pairBackoffMs = 0;
    vTaskDelay(pdMS_TO_TICKS(500));

    NimBLERemoteService* svc = cl->getService(r8::UUID_DATA_SERVICE);
    NimBLERemoteCharacteristic* tc = svc ? svc->getCharacteristic(r8::UUID_TELEMETRY) : nullptr;
    NimBLERemoteCharacteristic* ac = svc ? svc->getCharacteristic(r8::UUID_ALERTS) : nullptr;
    if (!tc || !ac || !tc->canNotify() || !ac->canNotify()) {
      dlog("[ble] data svc/chars missing: svc=%d t=%d a=%d", svc!=nullptr, tc!=nullptr, ac!=nullptr);
      cl->disconnect();
      NimBLEDevice::deleteClient(cl);
      vTaskDelay(pdMS_TO_TICKS(5000));
      continue;
    }
    dlog("[ble] T: read=%d notif=%d ind=%d", tc->canRead(), tc->canNotify(), tc->canIndicate());
    dlog("[ble] A: read=%d notif=%d ind=%d", ac->canRead(), ac->canNotify(), ac->canIndicate());
    bool okT = tc->subscribe(true, onTelemetry);
    bool okA = ac->subscribe(true, onAlerts);
    dlog("[ble] subscribe T=%s A=%s", okT ? "ok" : "FAIL", okA ? "ok" : "FAIL");
    if (!okT || !okA) {
      // Some devices only send data over an encrypted (paired) link. Try to secure it, then subscribe again.
      dlog("[ble] trying to pair...");
      NimBLEDevice::setSecurityAuth(true, false, true);
      NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);
      dlog("[ble] pair: %s", cl->secureConnection() ? "ok" : "FAILED");
      okT = tc->subscribe(true, onTelemetry);
      okA = ac->subscribe(true, onAlerts);
      dlog("[ble] resub T=%s A=%s", okT ? "ok" : "FAIL", okA ? "ok" : "FAIL");
    }
    // Read the current values once, so the real packet format shows up immediately.
    if (tc->canRead()) {
      std::string v = tc->readValue();
      dlog("[ble] tel read %uB: %.24s", (unsigned)v.size(), v.c_str());
      if (!v.empty()) handleTelemetry(v, false);
    }
    if (ac->canRead()) {
      std::string v = ac->readValue();
      dlog("[ble] alert read %uB: %.22s", (unsigned)v.size(), v.c_str());
      if (!v.empty()) handleAlerts(v, false);
    }
    setLink(true);
    dg::C.detConnects++; dg::linkUpMs = millis();
    dlog("[ble] detector link UP (#%u)", (unsigned)dg::C.detConnects);
#if RELAY
    relayLinkUp(cl, svc);
#endif

    // If no notification arrives within 4 s, fall back to reading the values once a second.
    uint32_t tLink = millis(), tPoll = 0;
    bool polling = false;
    while (cl->isConnected() && gLinkEnabled) {
      vTaskDelay(pdMS_TO_TICKS(50));
#if RELAY
      relayServiceWrites();
#endif
      if (gCmdReq) {
        char cmd[sizeof gCmdTxt];                 // copy first: the UI / USB may queue the next command once the flag clears
        strlcpy(cmd, (const char*)gCmdTxt, sizeof cmd);
        gCmdReq = false;
        NimBLERemoteService* cs = cl->getService(NimBLEUUID("1842467c-7cbc-11e9-8f9e-2a86e4085a59"));
        NimBLERemoteCharacteristic* cc = cs ? cs->getCharacteristic(NimBLEUUID("2c86686a-53dc-25b3-0c4a-f0e10c8dee20")) : nullptr;
        if (cc) { cc->writeValue((const uint8_t*)cmd, strlen(cmd), false); Serial.printf("[cmd] sent %s\n", cmd); }
        else Serial.println("[cmd] no command characteristic");
#if RELAY
        gRefreshAt = millis() + 800;     // re-read settings and print what changed
#endif
      }
#if DRIVE_LOG
      // Drive log: save a full settings dump ~10 s after each detector link-up (to map a new detector's settings).
      static uint32_t tSetDump = 0, dumpedFor = 0;
      if (dumpedFor != tLink) { if (!tSetDump) tSetDump = millis() + 10000; if ((int32_t)(millis() - tSetDump) >= 0) { gSetReq = true; dumpedFor = tLink; tSetDump = 0; } }
#endif
      if (gSetReq) {
        gSetReq = false;
        static const char* const su[] = {"2d86686a-53dc-25b3-0c4a-f0e10c8dee20", "5a87b4ef-3bfa-76a8-e642-92933c31434f",
                                          "6c290d2e-1c03-aca1-ab48-a9b908bae79e", "6eb675ab-8bd1-1b9a-7444-621e52ec6823",
                                          "15005991-b131-3396-014c-664c9867b917"};
        for (int i = 0; i < 5; i++) {
          NimBLERemoteCharacteristic* ch = svc->getCharacteristic(su[i]);
          if (!ch) { Serial.printf("[set] %d missing\n", i); continue; }
          NimBLERemoteDescriptor* ds = ch->getDescriptor(NimBLEUUID((uint16_t)0x2901));
          std::string nm = ds ? std::string(ds->readValue()) : std::string("?");
          std::string v = (i < 2) ? std::string(ch->readValue()) : std::string();
          for (int w = 0; w < 40 && Serial.availableForWrite() < 128; w++) vTaskDelay(pdMS_TO_TICKS(5));
          Serial.printf("[set] %d %.8s name=\"%s\" len=%u\n", i, su[i], nm.c_str(), (unsigned)v.size());
#if DRIVE_LOG
          { char h[96]; snprintf(h, sizeof h, "[set] %d %.8s name=\"%.20s\" len=%u", i, su[i], nm.c_str(), (unsigned)v.size()); dg::dlAppend('S', h); }
#endif
          for (size_t j = 0; j < v.size(); j += 16) {          // 16 bytes per line, flushed: USB CDC drops bytes on long bursts
            char ln[64]; int k = snprintf(ln, sizeof ln, "[set] %d %03u:", i, (unsigned)j);
            for (size_t b = j; b < v.size() && b < j + 16; b++) k += snprintf(ln + k, sizeof ln - k, "%02x", (uint8_t)v[b]);
            // Tx timeout is 0 on the T4-S3 (never stall without a PC), so wait for buffer room ourselves.
            for (int w = 0; w < 40 && Serial.availableForWrite() < 64; w++) vTaskDelay(pdMS_TO_TICKS(5));
            Serial.println(ln); vTaskDelay(pdMS_TO_TICKS(40));
#if DRIVE_LOG
            dg::dlAppend('S', ln);
#endif
          }
        }
      }
      if (gScanReq) { gScanReq = false; Serial.println("[ble] scan while linked"); scan->start(6, false); scan->clearResults(); }
      uint32_t notified;
      { Guard gd; notified = g.notifyCount; }
      if (!polling && notified == 0 && millis() - tLink > 4000) {
        polling = true;
        dlog("[ble] no notifications in 4s; polling");
      }
      // Alerts are only notified when they change. Re-read them every 2 s so a missed "all clear" can't leave a stale
      // alert (and its MUTE button) on screen.
      static uint32_t tSync = 0;
      if (!polling && millis() - tSync >= 2000) {
        tSync = millis();
        if (ac->canRead()) { std::string v = ac->readValue(); if (!v.empty()) handleAlerts(v, false); }
      }
      if (polling && millis() - tPoll >= 1000) {
        tPoll = millis();
        static uint32_t pn = 0;
        if (tc->canRead()) { std::string v = tc->readValue(); if ((pn++ % 5) == 0) dlog("[poll] tel %uB", (unsigned)v.size()); if (!v.empty()) handleTelemetry(v, false); }
        if (ac->canRead()) { std::string v = ac->readValue(); if (!v.empty()) handleAlerts(v, false); }
      }
    }
#if RELAY
    relayLinkDown();
#endif
    {
      uint32_t sec = (millis() - dg::linkUpMs) / 1000;
      dg::C.lastLinkSec = sec; if (sec > dg::C.longestLinkSec) dg::C.longestLinkSec = sec;
      if (gLinkEnabled) { dg::C.detDrops++; dlog("[ble] link was up %us, then dropped", (unsigned)sec); }
      else dlog("[ble] link closed from menu after %us", (unsigned)sec);
    }
    if (cl->isConnected()) cl->disconnect();   // link switched off in the menu

    NimBLEDevice::deleteClient(cl);
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}

#endif  // !DEMO_MODE

// ------------------------------------------------------------------ phone pairing mode
static void pairingOpen(uint32_t ms, const char* why) {
  gPairUntil = millis() + ms;
  gPairOn = true;
  dlog("[pair] pairing mode ON for %us (%s)", (unsigned)(ms / 1000), why);
}
static void pairingClose(const char* why) {
  if (!gPairOn) return;
  gPairOn = false;
  dlog("[pair] pairing mode OFF (%s)", why);
}

// ------------------------------------------------------------------ demo feed
#if DEMO_MODE
// Settings1 as read from an R8W (first 80 bytes, frame colour set to Red), so the demo
// shows the same colours and idle display as the real detector.
static const char* const kDemoSet1 =
    "010204040732ff010100013c00000100" "0101010101ffffffffffffff00010100" "010001ffff0102000100010101000100"
    "01000100010500040000010000000000" "01000100000001050608020003ff0201";
static void demoSettings() {
  std::string v;
  for (const char* h = kDemoSet1; h[0] && h[1]; h += 2) { char b[3] = {h[0], h[1], 0}; v.push_back((char)strtoul(b, nullptr, 16)); }
  r8::DetSettings d = r8::parseSettings1(v);
  d.laserGunId = true;                   // the detector's "Laser Gun ID" setting: on, so laser alerts name the gun
  Guard gd; g.det = d; g.detSeq++;
}
// Generates the same text the detector sends and runs it through the real parser.
static int gDemoPin = -1;                // "!demo <second>": hold the demo at one moment (screenshots); -1 = run
static char gDemoAlert[160] = "";        // "!alert <raw>": show this exact alert packet (demo build); "!alert" clears
static void demoFeed() {
  static uint32_t last = 0;
  if (millis() - last < 250) return;
  last = millis();
  if (!gLinkEnabled) return;             // menu "Radar link: OFF" pauses the demo feed too

  uint32_t t = gDemoPin >= 0 ? (uint32_t)gDemoPin : (millis() / 1000) % 56;
  int speed = gShot ? 62 : 55 + (int)(t % 7);
  char poi[40] = "0";
  char al[160] = "0&0&0&0";

  if (t < 6) {
    // idle
  } else if (t < 14) {
    snprintf(al, sizeof al, "1,00,K,%d,40,24.1520,F,1&0&0&0", 1 + (int)(t - 6));
  } else if (t < 20) {
    snprintf(al, sizeof al, "1,00,KA,%d,50,34.7000,S,1&0&0&0", 2 + (int)(t - 14));
  } else if (t < 26) {
    snprintf(al, sizeof al, "1,00,X,%d,30,10.5250,R,3&0&0&0", 8 - (int)(t - 20));   // in mute memory: UNLOCK
  } else if (t < 34) {
    snprintf(poi, sizeof poi, "SPEEDCAM,%d,45", 1500 - (int)(t - 26) * 180);
  } else if (t < 40) {
    snprintf(al, sizeof al, "1,01,LASER,8,0,1,0,1&0&0&0");      // as a real R8W sends it (laser test)
  } else if (t < 48) {
    snprintf(al, sizeof al, "1,00,K,3,40,24.1500,F,2&1,00,KA,%d,60,34.7000,S,1&1,00,X,2,20,10.5250,R,1&1,00,K,1,12,24.1990,F,1",
             4 + (int)(t - 40) % 4);
  }

  char tel[120];
  snprintf(tel, sizeof tel, "12.4&%s&NW,%d,640,C&0&12&D&D", poi, speed);

  r8::Telemetry tt;
  r8::AlertSnapshot aa;
  bool okT = r8::parseTelemetry(tel, tt);
  if (gDemoAlert[0]) strlcpy(al, gDemoAlert, sizeof al);
  bool okA = r8::parseAlerts(al, aa);
  Guard gd;
  g.connected = true;
  if (okT) { g.tel = tt; g.telMs = millis(); }
  if (okA) g.alerts = aa;
}
#endif

// ------------------------------------------------------------------ drawing (CYD; the T4-S3 UI is in t4s3_ui.h)
#if !T4S3
struct FontOpt { uint8_t font; uint8_t size; };

// Picks the first option whose width fits maxW (or the last), then draws.
static void drawFit(const char* txt, int x, int y, int maxW, uint16_t color,
                    const FontOpt* opts, int n, uint8_t datum) {
  int i = 0;
  for (; i < n; i++) {
    tft.setTextFont(opts[i].font);
    tft.setTextSize(opts[i].size);
    if (tft.textWidth(txt) <= maxW) break;
  }
  if (i == n) { tft.setTextFont(opts[n - 1].font); tft.setTextSize(opts[n - 1].size); }
  tft.setTextColor(color, C_BG);
  tft.setTextDatum(datum);
  tft.drawString(txt, x, y);
}

static void fillPara(int x, int y, int w, int h, int s, uint16_t c) {
  tft.fillTriangle(x + s, y, x + s + w, y, x + w, y + h, c);
  tft.fillTriangle(x + s, y, x + w, y + h, x, y + h, c);
}

static uint16_t segColor(int i) {
  if (i == 0) return C_GREEN;
  if (i <= 4) return C_YELLOW;
  if (i == 5) return C_ORANGE;
  return C_RED;
}

#endif  // !T4S3
// Regions (320x240 landscape):
//   speed box  x 4..102     arrow x 104..158     right panel x 160..318
//   status strip y 196..239
#ifdef HAVE_BRANDS
static const int NBRANDS = BRAND_COUNT;
#else
static const int NBRANDS = 0;
#endif
// gInfo: 0..IB_N-1 are the built-in choices, IB_N + k is car brand k (menu > Info box > Car brands)
enum { IB_SPEED, IB_VOLT, IB_COMPASS, IB_LOGO1, IB_LOGO2, IB_N };      // what the left box shows (menu > Info box)
static const char* const IB_NAME[IB_N] = {"Speed", "Voltage", "Compass", "Dodge", "Dodge R/T"};
static const int IB_BASIC = IB_LOGO1;      // Info box list rows that are picked directly (Speed, Voltage, Compass); logos live in Car brands
static int gInfo = IB_SPEED;

#if !T4S3
static void drawBoxFrame(bool alert) {
  tft.fillRect(0, 4, 104, 188, C_BG);
  uint16_t col = alert ? C_RED : C_DIMGRN;
  for (int i = 0; i < 4; i++) tft.drawRoundRect(6 + i, 10 + i, 92 - 2 * i, 170 - 2 * i, 18 - i, col);
}

// Big number with a small caption underneath (speed / voltage).
static void drawBoxNumber(const char* num, const char* caption) {
  static const FontOpt so[] = {{6, 1}, {4, 2}, {4, 1}};
  drawFit(num, 52, 80, 82, TFT_WHITE, so, 3, MC_DATUM);
  tft.setTextFont(4); tft.setTextSize(1);
  tft.setTextColor(TFT_WHITE, C_BG); tft.setTextDatum(MC_DATUM);
  tft.drawString(caption, 52, 138);
}

static int headingDeg(const std::string& h) {
  static const char* const n[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
  for (int i = 0; i < 8; i++) if (h == n[i]) return i * 45;
  return -1;
}

static void drawCompass(const std::string& heading) {
  const int cx = 52, cy = 64, R = 32;
  tft.drawCircle(cx, cy, R, TFT_WHITE);
  tft.drawCircle(cx, cy, R - 1, TFT_WHITE);
  for (int d = 0; d < 360; d += 45) {                       // eight ticks
    float a = d * 0.0174533f, sx = sinf(a), sy = -cosf(a);
    int len = (d % 90 == 0) ? 8 : 4;
    tft.drawLine(cx + (int)(sx * R), cy + (int)(sy * R), cx + (int)(sx * (R - len)), cy + (int)(sy * (R - len)), TFT_WHITE);
  }
  tft.setTextFont(2); tft.setTextSize(1);
  tft.setTextColor(C_AMBER, C_BG); tft.setTextDatum(MC_DATUM);
  tft.drawString("N", cx, 22);
  int deg = headingDeg(heading);
  if (deg >= 0) {                                           // needle points the way you are heading
    float a = deg * 0.0174533f, sx = sinf(a), sy = -cosf(a), px = -sy, py = sx;
    int tx = cx + (int)(sx * 26), ty = cy + (int)(sy * 26);
    int bx = cx - (int)(sx * 12), by = cy - (int)(sy * 12);
    int lx = cx + (int)(px * 7), ly = cy + (int)(py * 7), rx = cx - (int)(px * 7), ry = cy - (int)(py * 7);
    tft.fillTriangle(tx, ty, lx, ly, rx, ry, C_RED);
    tft.fillTriangle(bx, by, lx, ly, rx, ry, C_GRAY);
  }
  static const FontOpt ho[] = {{4, 2}, {4, 1}};
  drawFit(deg >= 0 ? heading.c_str() : "--", 52, 132, 82, TFT_WHITE, ho, 2, MC_DATUM);
}

// Logo images are the user's own, made by tools/make_logo.py (src/custom_logo1.h / custom_logo2.h).
// Without one, a generic car icon is drawn.
static void drawCarIcon() {
  const int cx = 52, cy = 98;
  const uint16_t body = RGB(190, 190, 190), glass = RGB(40, 60, 80);
  tft.fillRoundRect(cx - 36, cy - 6, 72, 26, 8, body);
  tft.fillTriangle(cx - 26, cy - 6, cx - 16, cy - 26, cx + 20, cy - 26, body);
  tft.fillTriangle(cx - 26, cy - 6, cx + 20, cy - 26, cx + 32, cy - 6, body);
  tft.fillTriangle(cx - 20, cy - 8, cx - 13, cy - 22, cx - 2, cy - 22, glass);
  tft.fillTriangle(cx - 20, cy - 8, cx - 2, cy - 22, cx - 2, cy - 8, glass);
  tft.fillTriangle(cx + 2, cy - 22, cx + 17, cy - 22, cx + 26, cy - 8, glass);
  tft.fillTriangle(cx + 2, cy - 22, cx + 26, cy - 8, cx + 2, cy - 8, glass);
  for (int i = -1; i <= 1; i += 2) {
    tft.fillCircle(cx + i * 22, cy + 20, 10, C_BG);
    tft.fillCircle(cx + i * 22, cy + 20, 8, RGB(70, 70, 70));
    tft.fillCircle(cx + i * 22, cy + 20, 3, body);
  }
}

static void drawLogo(int which) {
  const uint16_t* data = nullptr; int w = 0, h = 0;
#ifdef HAVE_BRANDS
  if (which >= IB_N && which - IB_N < NBRANDS) { const BrandImg& b = BRANDS[which - IB_N]; data = b.data; w = b.w; h = b.h; }
#endif
#ifdef HAVE_LOGO1
  if (which == IB_LOGO1) { data = LOGO1_DATA; w = LOGO1_W; h = LOGO1_H; }
#endif
#ifdef HAVE_LOGO2
  if (which == IB_LOGO2) { data = LOGO2_DATA; w = LOGO2_W; h = LOGO2_H; }
#endif
  if (!data) { drawCarIcon(); return; }
  tft.setSwapBytes(true);
  tft.pushImage(52 - w / 2, 95 - h / 2, w, h, data);
  tft.setSwapBytes(false);
}

static void drawInfo(int type, bool alert, bool hasSpeed, int speed, bool hasVolt, float volt, const std::string& heading) {
  if (type >= IB_LOGO1) {                          // logo modes (Dodge, R/T, car brands): no outline, just the picture
    tft.fillRect(0, 4, 104, 188, C_BG);
    drawLogo(type);
    return;
  }
  drawBoxFrame(alert);
  char buf[12];
  switch (type) {
    case IB_VOLT:
      if (hasVolt) snprintf(buf, sizeof buf, "%.1f", volt); else strcpy(buf, "--");
      drawBoxNumber(buf, "volts");
      break;
    case IB_COMPASS: drawCompass(heading); break;
    case IB_LOGO1:
    case IB_LOGO2:   drawLogo(type); break;
    default:
      if (hasSpeed) snprintf(buf, sizeof buf, "%d", speed); else strcpy(buf, "---");
      drawBoxNumber(buf, "mph");
  }
}

// Idle "scanning" bar: a bright head sweeps back and forth with a fading trail.
static void drawScan(int frame, bool first) {
  const int N = 14, x0 = 164, y0 = 92, w = 9, gap = 2, h = 34;
  if (first) {
    tft.fillRect(160, 68, 160, 88, C_BG);
    tft.setTextFont(2); tft.setTextSize(1);
    tft.setTextColor(C_GRAY, C_BG); tft.setTextDatum(TL_DATUM);
    tft.drawString("SCANNING", x0, y0 + h + 8);
  }
  int period = 2 * (N - 1);
  int ph = frame % period;
  int head = ph < N ? ph : period - ph;
  int dir = ph < N ? 1 : -1;                      // direction of travel
  for (int i = 0; i < N; i++) {
    int behind = (head - i) * dir;                // 0 = head, 1.. = trail
    uint16_t c = C_UNLIT;
    if (behind == 0) c = C_AMBER;
    else if (behind == 1) c = RGB(170, 125, 0);
    else if (behind == 2) c = RGB(95, 70, 0);
    else if (behind == 3) c = RGB(50, 38, 0);
    tft.fillRect(x0 + i * (w + gap), y0, w, h, c);
  }
}

static void drawArrow(bool show, char dir, uint16_t col) {
  tft.fillRect(104, 4, 56, 188, C_BG);
  if (!show) return;
  const int cx = 131, top = 14, bot = 178, hw = 24, head = 56, sw = 14;
  if (dir == 'F') {
    tft.fillTriangle(cx, top, cx - hw, top + head, cx + hw, top + head, col);
    tft.fillRect(cx - sw / 2, top + head - 1, sw, bot - (top + head) + 1, col);
  } else if (dir == 'R') {
    tft.fillTriangle(cx, bot, cx - hw, bot - head, cx + hw, bot - head, col);
    tft.fillRect(cx - sw / 2, top, sw, (bot - head) - top + 1, col);
  } else {  // side: double-headed horizontal arrow
    const int cy = (top + bot) / 2, L = 106, R = 156;
    tft.fillTriangle(L, cy, L + 22, cy - 26, L + 22, cy + 26, col);
    tft.fillTriangle(R, cy, R - 22, cy - 26, R - 22, cy + 26, col);
    tft.fillRect(L + 20, cy - 7, (R - 20) - (L + 20), 14, col);
  }
}

static void drawLabel(const char* txt, uint16_t col) {
  tft.fillRect(160, 4, 160, 62, C_BG);
  static const FontOpt lo[] = {{4, 2}, {4, 1}};
  drawFit(txt, 164, 10, 152, col, lo, 2, TL_DATUM);
}

static void drawFreq(const char* big, const char* unit, uint16_t col) {
  tft.fillRect(160, 68, 160, 88, C_BG);
  if (!big[0]) return;
  static const FontOpt fo[] = {{6, 1}, {4, 2}, {4, 1}};
  drawFit(big, 164, 72, 152, col, fo, 3, TL_DATUM);
  if (unit[0]) {
    tft.setTextFont(4); tft.setTextSize(1);
    tft.setTextColor(col, C_BG); tft.setTextDatum(TL_DATUM);
    tft.drawString(unit, 164, 126);
  }
}

static void drawBar(bool show, int strength, const char* text, uint16_t col) {
  tft.fillRect(158, 156, 162, 36, C_BG);
  if (show) {
    for (int i = 0; i < 8; i++)
      fillPara(162 + i * 18, 162, 16, 24, 6, i < strength ? segColor(i) : C_UNLIT);
  } else if (text[0]) {
    tft.setTextFont(4); tft.setTextSize(1);
    tft.setTextColor(col, C_BG); tft.setTextDatum(TL_DATUM);
    tft.drawString(text, 164, 162);
  }
}

static void drawStatus(const char* txt, uint16_t col, const char* txt2 = "") {
  tft.fillRect(0, 196, 320, 44, C_BG);
  tft.setTextFont(2); tft.setTextSize(1);
  tft.setTextColor(col, C_BG); tft.setTextDatum(TL_DATUM);
  tft.drawString(txt, 8, txt2[0] ? 198 : 204);
  if (txt2[0]) {
    tft.setTextColor(C_GRAY, C_BG);
    tft.drawString(txt2, 8, 218);
  }
}

static void drawMuteButton(bool muted) {
  const int x = 212, y = 200, w = 104, h = 36;
  tft.fillRoundRect(x, y, w, h, 8, muted ? C_BG : C_AMBER);
  tft.drawRoundRect(x, y, w, h, 8, C_AMBER);
  tft.setTextFont(4); tft.setTextSize(1);
  tft.setTextColor(muted ? C_AMBER : TFT_BLACK, muted ? C_BG : C_AMBER);
  tft.setTextDatum(MC_DATUM);
  tft.drawString(muted ? "UNMUTE" : "MUTE", x + w / 2, y + h / 2);
}

#endif  // !T4S3

// ------------------------------------------------------------------ view model
enum Mode : uint8_t { M_SEARCH, M_NODATA, M_IDLE, M_CAM, M_ALERT };

struct View {
  Mode mode = M_SEARCH;
  bool connected = false;
  bool hasSpeed = false; int speed = 0;
  bool muted = false; int muteVal = -1;
  std::string band; bool hasFreq = false; float freq = 0; int strength = 0; char dir = 'F'; int laserId = -1;
  std::string camKind; int camDist = -1; int camLimit = -1;
  bool hasVolt = false; float volt = 0;
  std::string heading;
  int extraAlerts = 0;
  bool linkOn = true;
  uint32_t pktOk = 0, pktBad = 0;     // diagnostics, shown while connected but no telemetry yet
  char raw[48] = "";
};

static View buildView() {
  Shared s;
  { Guard gd; s = g; }
  View v;
  uint32_t now = millis();
  v.connected = s.connected;
  v.linkOn = gLinkEnabled;
  v.pktOk = s.pktOk; v.pktBad = s.pktBad;
  strlcpy(v.raw, s.lastRaw, sizeof v.raw);
  v.hasSpeed = s.tel.hasSpeed; v.speed = s.tel.speed;
  v.hasVolt = s.tel.hasVoltage; v.volt = s.tel.voltage;
  if (s.tel.hasHeading) v.heading = s.tel.heading;

  bool fresh = s.telMs != 0 && (now - s.telMs) < 5000;
  int p = r8::primaryAlert(s.alerts);

  if (!s.connected) {
    v.mode = M_SEARCH;
  } else if (p >= 0) {
    // NOTE: the alert characteristic only notifies on change, so there's no staleness
    // timeout here; the alert clears when the detector sends an all-clear snapshot or
    // the link drops.
    const r8::Alert& a = s.alerts.alerts[p];
    v.mode = M_ALERT;
    v.band = r8::prettyBand(a.band);
    v.hasFreq = a.hasFreq; v.freq = a.freqGhz;
    v.strength = a.strength; v.dir = a.dir; v.muted = a.muted; v.muteVal = a.muteVal; v.laserId = a.laserId;
    v.extraAlerts = (int)s.alerts.alerts.size() - 1;
  } else if (!fresh) {
    v.mode = M_NODATA;
  } else if (s.tel.camActive) {
    v.mode = M_CAM;
    v.camKind = s.tel.camKind; v.camDist = s.tel.camDistFt; v.camLimit = s.tel.camLimit;
  } else {
    v.mode = M_IDLE;
  }
  return v;
}

static char lastKey[6][128];
static bool needFull = true;

// ------------------------------------------------------------------ HUD mirror mode
static Preferences prefs;
enum { LY_NORMAL, LY_FLIP, LY_HUD, LY_HUDFLIP, LY_N };    // menu > Screen layout
static const char* const LY_NAME[LY_N] = {"Normal", "Flip", "HUD", "HUD flip"};
static int gLayout = LY_NORMAL;
#define FLIP_ROT ((TFT_ROT) == 1 ? 3 : 1)                    // upside-down version of the normal landscape
#define HUD_FLIP_ROT ((HUD_MIRROR_ROT) == 7 ? 5 : 7)        // mirrored AND upside down
static int layoutRotation() {
  switch (gLayout) {
    case LY_FLIP:    return FLIP_ROT;
    case LY_HUD:     return HUD_MIRROR_ROT;
    case LY_HUDFLIP: return HUD_FLIP_ROT;
    default:         return TFT_ROT;
  }
}
// The menu is never mirrored; in the Flip layouts it is drawn upside down too so it reads the right way up.
static bool menuFlipped() { return gLayout == LY_FLIP || gLayout == LY_HUDFLIP; }
static int menuRotation() { return menuFlipped() ? FLIP_ROT : TFT_ROT; }

#if !T4S3
static void applyOrientation() {
  tft.setRotation(layoutRotation());
  needFull = true;                       // repaint everything in the new orientation
}
#endif

// ------------------------------------------------------------------ brightness
static const uint8_t BR_PCT[] = {5, 15, 30, 50, 75, 100};
static const int BR_N = sizeof(BR_PCT) / sizeof(BR_PCT[0]);
// Arrow colours (menu > Arrow colors). Index into AC_RGB; one setting per band group.
enum { AC_RED, AC_BLUE, AC_GREEN, AC_ORANGE, AC_YELLOW, AC_WHITE, AC_VIOLET, AC_N };
static const char* const AC_NAME[AC_N] = {"Red", "Blue", "Green", "Orange", "Yellow", "White", "Violet"};
static const uint16_t AC_RGB[AC_N] = {RGB(255, 30, 20), RGB(40, 110, 255), RGB(0, 220, 60), RGB(255, 130, 0),
                                       RGB(255, 220, 0), RGB(255, 255, 255), RGB(170, 70, 255)};
enum { AB_X, AB_K, AB_KA, AB_MR, AB_CAM, AB_LASER, AB_CLEAR, AB_N };   // AB_CLEAR: the idle "CLEAR" text; value AC_N = hidden
static const char* const AB_NAME[AB_N] = {"X band", "K band", "Ka band", "MRCD / MRCT", "Gatso / camera", "Laser", "Clear text"};
static uint8_t gArrowCol[AB_N] = {AC_RED, AC_YELLOW, AC_BLUE, AC_RED, AC_RED, AC_RED, AC_GREEN};   // defaults
static uint16_t dimColor(uint16_t c) {     // ~40% brightness, for muted alerts
  int r = ((c >> 11) & 31) * 2 / 5, g = ((c >> 5) & 63) * 2 / 5, b = (c & 31) * 2 / 5;
  return (uint16_t)((r << 11) | (g << 5) | b);
}
static int arrowGroup(const std::string& bandIn) {
  std::string band = bandIn;                                   // display name is mixed case ("Ka")
  for (size_t i = 0; i < band.size(); i++) band[i] = (char)toupper((unsigned char)band[i]);
  if (band == "X") return AB_X;
  if (band == "K" || band == "K POP") return AB_K;
  if (band == "KA" || band == "KA POP") return AB_KA;
  if (band == "LASER") return AB_LASER;
  if (band == "MRCD" || band == "MRCT" || band == "RT3" || band == "RT4") return AB_MR;
  return AB_X;
}
static int gBright = BR_N - 1;           // index into BR_PCT; default 100%
#if T4S3
static int gBrightPct = 100;             // T4-S3: menu slider, 5..100 % (Preferences "bpct")
#endif

static void applyBrightness() {
#if T4S3
  t4::setBrightness((uint8_t)((uint32_t)gBrightPct * 255 / 100));
#else
  ledcWrite(BL_CH, (uint32_t)BR_PCT[gBright] * 255 / 100);
#endif
}

static void setLinkEnabled(bool on) {
  gLinkEnabled = on;
  if (!on) {                              // drop what's on screen right away
    Guard gd;
    g.connected = false;
    g.alerts = r8::AlertSnapshot();
    g.telMs = 0;
  }
  Serial.printf("[link] radar link %s\n", on ? "ON" : "OFF");
}

// ------------------------------------------------------------------ touch calibration (CYD only)
#if !T4S3
// Menu > "Calibrate touch": tap four crosshairs; the measured mapping is stored in flash and shared
// with every build of this project. BOOT button cancels. Drawn in the normal orientation.
static void drawCross(int x, int y, uint16_t col) {
  tft.drawFastHLine(x - 14, y, 29, col);
  tft.drawFastVLine(x, y - 14, 29, col);
  tft.drawCircle(x, y, 8, col);
}

static void calMessage(const char* l1, const char* l2, uint16_t col) {
  tft.fillScreen(C_BG);
  tft.setTextFont(4); tft.setTextSize(1);
  tft.setTextColor(col, C_BG);
  tft.setTextDatum(MC_DATUM);
  tft.drawString(l1, 160, 100);
  if (l2 && l2[0]) {
    tft.setTextFont(2);
    tft.setTextColor(TFT_WHITE, C_BG);
    tft.drawString(l2, 160, 140);
  }
}

// Waits for a press, averages the raw readings while it is held, then waits for release.
// False on timeout (20 s) or if BOOT is pressed.
static bool captureRaw(int& outRx, int& outRy) {
  int x, y, rx, ry;
  uint32_t t0 = millis();
  while (xt::read(x, y, &rx, &ry) && millis() - t0 < 5000) delay(10);   // let go first
  delay(150);
  t0 = millis();
  while (!xt::read(x, y, &rx, &ry)) {
    if (digitalRead(BOOT_BUTTON_PIN) == LOW) return false;
    if (millis() - t0 > 20000) return false;
    delay(10);
  }
  long sx = 0, sy = 0; int n = 0;
  uint32_t t1 = millis();
  while (millis() - t1 < 350) {
    if (xt::read(x, y, &rx, &ry)) { sx += rx; sy += ry; n++; }
    delay(8);
  }
  if (n < 5) return false;
  outRx = (int)(sx / n); outRy = (int)(sy / n);
  t0 = millis();
  while (xt::read(x, y, &rx, &ry) && millis() - t0 < 5000) delay(10);   // wait for release
  return true;
}

static void runTouchCalibration() {
  uint32_t t = millis();
  while (digitalRead(BOOT_BUTTON_PIN) == LOW && millis() - t < 3000) delay(10);   // button from the menu

  tft.setRotation(TFT_ROT);
  const int px[4] = {xt::kTx0, xt::kTx1, xt::kTx1, xt::kTx0};
  const int py[4] = {xt::kTy0, xt::kTy0, xt::kTy1, xt::kTy1};
  int rx[4], ry[4];
  for (int i = 0; i < 4; i++) {
    tft.fillScreen(C_BG);
    drawCross(px[i], py[i], C_AMBER);
    char msg[40];
    snprintf(msg, sizeof msg, "Tap the + with a fingertip (%d of 4)", i + 1);
    tft.setTextFont(2); tft.setTextSize(1);
    tft.setTextColor(TFT_WHITE, C_BG);
    tft.setTextDatum(MC_DATUM);
    tft.drawString(msg, 160, 112);
    tft.setTextColor(C_GRAY, C_BG);
    tft.drawString("BOOT button = cancel", 160, 132);
    if (!captureRaw(rx[i], ry[i])) {
      calMessage("Calibration cancelled", "old settings kept", C_AMBER);
      delay(1200);
      return;
    }
    drawCross(px[i], py[i], C_GREEN);
    delay(250);
  }

  xt::Cal c;
  if (!xt::fitCal(rx, ry, c)) {
    calMessage("Calibration failed", "taps were too close together - try again", C_RED);
    delay(2000);
    return;
  }
  xt::cal() = c;
  xt::saveCal(prefs);
  Serial.printf("[touch] calibrated: swap=%d aL=%.0f aR=%.0f bT=%.0f bB=%.0f\n", c.swap, c.aL, c.aR, c.bT, c.bB);

  // Quick check: a dot follows the finger. Tap the DONE button in the middle to finish (BOOT button also works).
  const int bx = 100, by = 98, bw = 120, bh = 44;
  tft.fillScreen(C_BG);
  tft.setTextFont(4); tft.setTextSize(1); tft.setTextDatum(MC_DATUM);
  tft.setTextColor(C_GREEN, C_BG); tft.drawString("Saved", 160, 28);
  tft.setTextFont(2); tft.setTextColor(TFT_WHITE, C_BG);
  tft.drawString("Touch the screen to test: the dot follows your finger", 160, 56);
  tft.fillRoundRect(bx, by, bw, bh, 10, C_AMBER);
  tft.setTextFont(4); tft.setTextColor(TFT_BLACK, C_AMBER); tft.drawString("Done", 160, by + bh / 2);
  tft.setTextFont(2); tft.setTextColor(C_GRAY, C_BG);
  tft.drawString("or press the BOOT button", 160, 224);
  {
    uint32_t t1 = millis();
    while (millis() - t1 < 120000 && digitalRead(BOOT_BUTTON_PIN) != LOW) {
      int x, y;
      if (xt::read(x, y)) {
        if (x >= bx && x < bx + bw && y >= by && y < by + bh) break;               // DONE
        tft.fillCircle(x, y, 5, TFT_MAGENTA);
      }
      delay(10);
    }
  }
  uint32_t t2 = millis();
  while (digitalRead(BOOT_BUTTON_PIN) == LOW && millis() - t2 < 3000) delay(10);
  { int x, y; t2 = millis(); while (xt::read(x, y) && millis() - t2 < 3000) delay(10); }   // wait for the finger to lift
}
#endif  // !T4S3

// ------------------------------------------------------------------ menu (touch + one button), CYD
#if !T4S3
// Touch: tap anywhere on the main screen to open the menu, tap a row to change it, tap EXIT to close.
// BOOT button (GPIO0, active low): hold ~0.7 s opens the menu; in the menu a short press moves to the
// next row and a ~0.7 s hold changes/selects it.
// The menu stays open until EXIT is chosen (no idle timeout). With MENU_CLOSE_ON_ALERT it also closes when
// an alert or camera warning arrives. The menu is always drawn in the normal (readable) orientation; HUD
// mirroring applies to the main screen only and is restored when the menu closes.
enum { MI_BRIGHT, MI_INFO, MI_ARROW, MI_LAYOUT, MI_LINK, MI_CALIB, MI_DIAG, MI_EXIT, MI_COUNT };
enum { P_MAIN, P_ARROW, P_INFO, P_LAYOUT, P_BRAND, P_DIAG };
static int menuPage = P_MAIN;
static const uint32_t LONG_MS = 700;
static const int MENU_Y0 = 30, MENU_STEP = 30, MENU_ROW_H = 27;      // every page: up to 7 rows
// Car-brand picker: 2 columns x 6 rows per page, with PREV / BACK / NEXT along the bottom.
// The picker lists every brand plus the owner's own Dodge and Dodge R/T images, alphabetically. Each entry is the
// gInfo value it selects (IB_LOGO1, IB_LOGO2 or IB_N + brand index).
static const char* infoName(int v) {
#ifdef HAVE_BRANDS
  if (v >= IB_N && v - IB_N < NBRANDS) return BRANDS[v - IB_N].name;
#endif
  return v < IB_N ? IB_NAME[v] : "";
}
static uint8_t pickList[NBRANDS + 2];
static int NPICK = 0;
static void buildPickList() {
  NPICK = 0;
#ifdef HAVE_LOGO1
  pickList[NPICK++] = IB_LOGO1;
#endif
#ifdef HAVE_LOGO2
  pickList[NPICK++] = IB_LOGO2;
#endif
  for (int i = 0; i < NBRANDS; i++) pickList[NPICK++] = (uint8_t)(IB_N + i);
  for (int i = 1; i < NPICK; i++) {                                  // insertion sort by name
    uint8_t v = pickList[i]; int j = i - 1;
    while (j >= 0 && strcasecmp(infoName(pickList[j]), infoName(v)) > 0) { pickList[j + 1] = pickList[j]; j--; }
    pickList[j + 1] = v;
  }
}
static int pickIndexOf(int v) { for (int i = 0; i < NPICK; i++) if (pickList[i] == v) return i; return -1; }
static const int BR_PER_PAGE = 12;
static int brandPage = 0;
static inline int brandPages() { return (NPICK + BR_PER_PAGE - 1) / BR_PER_PAGE; }
static inline int brandOnPage() { int n = NPICK - brandPage * BR_PER_PAGE; return n > BR_PER_PAGE ? BR_PER_PAGE : n; }
static const int BP_Y_CTRL = MENU_Y0 + 6 * MENU_STEP;                  // y of the PREV / BACK / NEXT row
static inline int pageRows() {
  switch (menuPage) {
    case P_BRAND:  return brandOnPage() + 3;    // brands on this page, PREV, BACK, NEXT
    case P_ARROW:  return AB_N + 1;      // + BACK
    case P_INFO:   return NPICK ? IB_BASIC + 2 : IB_BASIC + 1;      // + "Car brands >" + BACK
    case P_LAYOUT: return LY_N + 1;
    case P_DIAG:   return 2;             // Wi-Fi log page toggle, BACK
    default:       return MI_COUNT;
  }
}
static inline bool compactPage() { return menuPage == P_MAIN || menuPage == P_ARROW || menuPage == P_DIAG; }   // 8 rows: tighter spacing, font 2
static inline int rowY(int i) { return menuPage == P_DIAG ? 184 + i * 28 : MENU_Y0 + i * (compactPage() ? 26 : MENU_STEP); }
static inline int rowH() { return menuPage == P_DIAG ? 24 : (compactPage() ? 23 : MENU_ROW_H); }
static bool menuOpen = false;
static bool menuDirty = false;
static int menuSel = 0;

static void openMenu() {
  menuOpen = true; menuPage = P_MAIN; menuSel = 0; menuDirty = true;
  tft.setRotation(menuRotation());        // menu is never mirrored
}

static void closeMenu() {
  menuOpen = false;
  applyOrientation();                     // back to the HUD orientation + repaint the main screen
}

static void menuActivate() {
  if (menuPage == P_BRAND) {
    const int nb = brandOnPage();
    if (menuSel < nb) {                                             // a brand
      gInfo = pickList[brandPage * BR_PER_PAGE + menuSel];
      prefs.putUChar("ibox", (uint8_t)gInfo);
    } else if (menuSel == nb) {                                     // PREV
      brandPage = (brandPage + brandPages() - 1) % brandPages(); menuSel = 0;
    } else if (menuSel == nb + 1) {                                 // BACK
      menuPage = P_INFO; menuSel = IB_BASIC;
    } else {                                                        // NEXT
      brandPage = (brandPage + 1) % brandPages(); menuSel = 0;
    }
    menuDirty = true;
    return;
  }
  if (menuPage == P_INFO && menuSel == IB_BASIC && NPICK) {           // "Car brands >"
    menuPage = P_BRAND;
    int pi = pickIndexOf(gInfo);
    brandPage = pi >= 0 ? pi / BR_PER_PAGE : 0;
    menuSel = pi >= 0 ? pi % BR_PER_PAGE : 0;
    menuDirty = true;
    return;
  }
  if (menuPage != P_MAIN) {
    const int n = pageRows() - 1;                                   // row index of BACK
    if (menuSel == n) {                                             // BACK
      menuSel = (menuPage == P_ARROW) ? MI_ARROW : (menuPage == P_INFO ? MI_INFO : (menuPage == P_DIAG ? MI_DIAG : MI_LAYOUT));
      menuPage = P_MAIN;
    } else if (menuPage == P_DIAG) {
      if (dg::wifiOn) dg::wifiStop(); else dg::wifiStart(prefs);
    } else if (menuPage == P_ARROW) {
      const int lim = (menuSel == AB_CLEAR) ? AC_N + 1 : AC_N;      // Clear text has an extra "Off" value
      gArrowCol[menuSel] = (uint8_t)((gArrowCol[menuSel] + 1) % lim);
      prefs.putBytes("acol", gArrowCol, AB_N);
    } else if (menuPage == P_INFO) {
      gInfo = menuSel;
      prefs.putUChar("ibox", (uint8_t)gInfo);
    } else {                                                        // layout
      gLayout = menuSel;
      prefs.putUChar("layout", (uint8_t)gLayout);
      tft.setRotation(menuRotation());                              // Flip turns the menu over right away
    }
    menuDirty = true;
    return;
  }
  switch (menuSel) {
    case MI_INFO:   menuPage = P_INFO;   menuSel = gInfo < IB_BASIC ? gInfo : (NPICK ? IB_BASIC : 0); break;   // start on the current one
    case MI_ARROW:  menuPage = P_ARROW;  menuSel = 0;       break;
    case MI_LAYOUT: menuPage = P_LAYOUT; menuSel = gLayout; break;
    case MI_DIAG:   menuPage = P_DIAG;   menuSel = 0;       break;
    case MI_BRIGHT:
      gBright = (gBright + 1) % BR_N;
      prefs.putUChar("bright", (uint8_t)gBright);
      applyBrightness();
      break;
    case MI_LINK:
      setLinkEnabled(!gLinkEnabled);
      break;
    case MI_CALIB:
#if T4S3
      break;                                     // greyed out: this touch screen is factory calibrated
#endif
      runTouchCalibration();
      tft.setRotation(menuRotation());
      break;
    case MI_EXIT:
      closeMenu();
      return;
  }
  menuDirty = true;
}

static void pollButton() {
  static bool pressed = false, fired = false;
  static uint32_t t0 = 0;
  bool down = (digitalRead(BOOT_BUTTON_PIN) == LOW);
  uint32_t now = millis();
  if (down && !pressed) {
    pressed = true; fired = false; t0 = now;
  } else if (down && pressed && !fired && now - t0 >= LONG_MS) {
    fired = true;
    if (!menuOpen) openMenu(); else menuActivate();
  } else if (!down && pressed) {
    pressed = false;
    if (!fired && now - t0 >= 30 && menuOpen) {          // short press: next item
      menuSel = (menuSel + 1) % pageRows();
      menuDirty = true;
    }
  }
}

static void pollTouch() {
  static bool wasDown = false;
  static uint32_t lastAct = 0;
  int x, y;
  bool down = xt::read(x, y);
  uint32_t now = millis();
  if (down && !wasDown && now - lastAct > 250) {          // act once per press
    lastAct = now;
    if (!menuOpen) {
      if (gBtnVisible) {                                              // alert on screen: only the MUTE button reacts
        int sx = x, sy = y;                                           // touch in normal coordinates -> drawn coordinates
        if (gLayout == LY_FLIP || gLayout == LY_HUD)     sx = 319 - sx;
        if (gLayout == LY_FLIP || gLayout == LY_HUDFLIP) sy = 239 - sy;
        if (!(sx >= 200 && sy >= 194)) {
#if DEMO_MODE
          openMenu();                                                 // demo alerts never end: keep the menu reachable
#endif
        } else {
#if DEMO_MODE
          gCmdMs = millis();                                          // demo: no detector, just show the feedback
          gBtnMuted = !gBtnMuted;
#else
          gMuteReq = gBtnMuted ? 0 : 1;                               // MUTE -> UNMUTE -> MUTE ... on every press
          gBtnMuted = !gBtnMuted;
          gCmdMs = millis();
#endif
        }
      } else {
        openMenu();
      }
    } else {
      if (menuFlipped()) { x = 319 - x; y = 239 - y; }               // menu drawn upside down
      if (menuPage == P_BRAND) {
        const int nb = brandOnPage();
        if (y >= BP_Y_CTRL && y < BP_Y_CTRL + MENU_ROW_H) {          // PREV / BACK / NEXT
          menuSel = nb + (x < 108 ? 0 : (x < 212 ? 1 : 2));
          menuActivate();
        } else if (y >= MENU_Y0 && y < MENU_Y0 + 6 * MENU_STEP) {    // brand grid
          int col = x < 160 ? 0 : 1, row = (y - MENU_Y0) / MENU_STEP;
          int i = row * 2 + col;
          if (i < nb && (y - MENU_Y0) % MENU_STEP < MENU_ROW_H) { menuSel = i; menuActivate(); }
        }
      } else if (x >= 6 && x < 314)
      for (int i = 0; i < pageRows(); i++) {
        int ry = rowY(i);
        if (y >= ry && y < ry + rowH()) { menuSel = i; menuActivate(); break; }
      }
    }
  }
  wasDown = down;
}

static void renderMenu(const View& v) {
  static int lastLinkKey = -1;
  int linkKey = (gLinkEnabled ? 2 : 0) + (v.connected ? 1 : 0);
  if (linkKey != lastLinkKey) { lastLinkKey = linkKey; menuDirty = true; }
  static uint32_t lastSeq = 0; static int lastWifi = -1;
  if (menuPage == P_DIAG) {                                        // live page: redraw when the log changes
    int wk = (dg::wifiOn ? 1 : 0) + (dg::staIp[0] ? 2 : 0);
    if (dg::seq != lastSeq || wk != lastWifi) { lastSeq = dg::seq; lastWifi = wk; menuDirty = true; }
  }
  if (!menuDirty) return;
  menuDirty = false;

  tft.fillScreen(C_BG);
  tft.setTextFont(4); tft.setTextSize(1);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(C_AMBER, C_BG);
  static const char* const titles[6] = {"MENU", "COLOR SETTINGS", "INFO BOX", "SCREEN LAYOUT", "CAR BRANDS", "DIAGNOSTICS"};
  tft.drawString(titles[menuPage], 10, 2);
  if (menuPage == P_BRAND) {
    char pg[16]; snprintf(pg, sizeof pg, "%d / %d", brandPage + 1, brandPages());
    tft.setTextFont(2); tft.setTextColor(C_GRAY, C_BG); tft.setTextDatum(TR_DATUM);
    tft.drawString(pg, 314, 8);
    const int nb = brandOnPage();
    for (int i = 0; i < nb + 3; i++) {
      const bool sel = (i == menuSel);
      int x, y, w;
      if (i < nb) { x = 6 + (i % 2) * 156; y = MENU_Y0 + (i / 2) * MENU_STEP; w = 152; }
      else { int k = i - nb; static const int cx[3] = {6, 110, 214}; static const int cw[3] = {96, 100, 100}; x = cx[k]; w = cw[k]; y = BP_Y_CTRL; }
      const bool ctrl = i >= nb;
      const uint16_t bg = sel ? C_AMBER : C_BG;
      const uint16_t fg = sel ? TFT_BLACK : (ctrl ? C_AMBER : TFT_WHITE);
      if (sel) tft.fillRoundRect(x, y, w, MENU_ROW_H, 8, bg);
      else     tft.drawRoundRect(x, y, w, MENU_ROW_H, 8, ctrl ? C_AMBER : C_UNLIT);
      tft.setTextColor(fg, bg);
      if (!ctrl) {
        const int v = pickList[brandPage * BR_PER_PAGE + i];
        tft.setTextFont(2); tft.setTextDatum(ML_DATUM);
        tft.drawString(infoName(v), x + 8, y + MENU_ROW_H / 2);
        if (gInfo == v) tft.fillCircle(x + w - 12, y + MENU_ROW_H / 2, 4, fg);
      } else {
        static const char* const cn[3] = {"< PREV", "BACK", "NEXT >"};
        tft.setTextFont(4); tft.setTextDatum(MC_DATUM);
        tft.drawString(cn[i - nb], x + w / 2, y + MENU_ROW_H / 2);
      }
    }
    return;
  }
  tft.setTextFont(2);
  tft.setTextColor(C_GRAY, C_BG);
  tft.setTextDatum(TR_DATUM);
  if (menuPage == P_MAIN)       tft.drawString("tap a row  |  BOOT: tap=next, hold=select", 314, 8);
  else if (menuPage == P_ARROW) tft.drawString("tap a row to change its colour", 314, 8);
  else if (menuPage == P_DIAG)  tft.drawString("log, also on COM port (send l)", 314, 8);
  else                          tft.drawString("tap a row to choose it", 314, 8);

  if (menuPage == P_DIAG) {
    char b[128];
    tft.setTextFont(1); tft.setTextDatum(TL_DATUM);
    snprintf(b, sizeof b, "boot#%u det: up%u drop%u  phone: up%u drop%u  heap%uk", dg::rBoot, (unsigned)dg::C.detConnects,
             (unsigned)dg::C.detDrops, (unsigned)dg::C.phoneConnects, (unsigned)dg::C.phoneDrops, (unsigned)(ESP.getMinFreeHeap() / 1024));
    tft.setTextColor(C_AMBER, C_BG); tft.drawString(b, 6, 30);
    const int n = dg::lineCount(), show = n < 12 ? n : 12;
    tft.setTextColor(TFT_WHITE, C_BG);
    for (int k = 0; k < show; k++) {
      if (dg::line(n - show + k, b, sizeof b, true)) { char c[56]; snprintf(c, sizeof c, "%.52s", b); tft.drawString(c, 6, 42 + k * 11); }
    }
    if (dg::wifiOn) {
      tft.setTextColor(C_GREEN, C_BG);
      snprintf(b, sizeof b, "join R8CYD-LOG  pw r8cyd-diag  ->  192.168.4.1%s%s", dg::staIp[0] ? "  home:" : "", dg::staIp);
      tft.drawString(b, 6, 176);
    }
  }
  static const char* const names[MI_COUNT] = {"Brightness", "Info Box", "Color Settings", "Screen Layout", "Radar Link", "Calibrate Touch", "Diagnostics", "EXIT MENU"};
  for (int i = 0; i < pageRows(); i++) {
    const int y = rowY(i), rh = rowH();
    const bool sel = (i == menuSel);
    const bool isExit = (menuPage == P_MAIN ? i == MI_EXIT : i == pageRows() - 1);   // EXIT MENU / BACK
    const uint16_t bg = sel ? C_AMBER : C_BG;
    const bool unused = T4S3 && menuPage == P_MAIN && i == MI_CALIB;   // greyed out: not needed on the AMOLED board
    const uint16_t fg = sel ? TFT_BLACK : (unused ? C_GRAY : (isExit ? C_AMBER : TFT_WHITE));
    if (sel) tft.fillRoundRect(6, y, 308, rh, 8, bg);
    else     tft.drawRoundRect(6, y, 308, rh, 8, isExit ? C_AMBER : C_UNLIT);

    char val[16] = "";
    const char* name = "";
    if (menuPage == P_MAIN) {
      name = names[i];
      switch (i) {
        case MI_BRIGHT: snprintf(val, sizeof val, "%d%%", BR_PCT[gBright]); break;
        case MI_INFO:   strlcpy(val, gInfo < IB_N ? IB_NAME[gInfo] : infoName(gInfo), sizeof val); break;   // never index IB_NAME with a brand value
        case MI_ARROW:  strcpy(val, ">"); break;
        case MI_LAYOUT: strlcpy(val, LY_NAME[gLayout], sizeof val); break;
        case MI_CALIB:  if (T4S3) strcpy(val, "not needed"); break;
        case MI_LINK:
          if (!gLinkEnabled) strcpy(val, "OFF");
          else strcpy(val, v.connected ? "linked" : "searching");
          break;
        default: break;
      }
    } else if (menuPage == P_ARROW && i < AB_N) {
      name = AB_NAME[i];
      strlcpy(val, gArrowCol[i] < AC_N ? AC_NAME[gArrowCol[i]] : "Off", sizeof val);
    } else if (menuPage == P_DIAG && i == 0) {
      name = "Wi-Fi log page";
      strcpy(val, dg::wifiOn ? "ON" : "OFF");
    } else if (menuPage == P_INFO && i < IB_BASIC) {
      name = IB_NAME[i];
    } else if (menuPage == P_INFO && i == IB_BASIC && NPICK) {
      name = "Car brands";
      strcpy(val, gInfo >= IB_BASIC ? "ON  >" : ">");
    } else if (menuPage == P_LAYOUT && i < LY_N) {
      name = LY_NAME[i];
    } else {
      name = "BACK";
    }
    tft.setTextFont(compactPage() ? 2 : 4); tft.setTextSize(1);
    tft.setTextColor(fg, bg);
    if (isExit) {
      tft.setTextDatum(MC_DATUM);
      tft.drawString(name, 160, y + rh / 2);
    } else {
      tft.setTextDatum(ML_DATUM);
      tft.drawString(name, 16, y + rh / 2);
      tft.setTextDatum(MR_DATUM);
      if ((menuPage == P_INFO && i < IB_BASIC) || menuPage == P_LAYOUT) {   // radio button: filled = current choice
        const bool cur = (menuPage == P_INFO ? gInfo : gLayout) == i;
        tft.drawCircle(296, y + rh / 2, 8, fg);
        if (cur) tft.fillCircle(296, y + rh / 2, 5, fg);
      } else if (menuPage == P_ARROW) {
        const uint16_t sw = gArrowCol[i] < AC_N ? AC_RGB[gArrowCol[i]] : bg;
        tft.fillRoundRect(282, y + 4, 26, rh - 8, 4, sw);
        tft.drawRoundRect(282, y + 4, 26, rh - 8, 4, sel ? TFT_BLACK : C_GRAY);
        tft.drawString(val, 274, y + rh / 2);
      } else {
        tft.drawString(val, 304, y + rh / 2);
      }
    }
  }
}

static bool dirty(int idx, const char* key) {
  if (needFull || strcmp(lastKey[idx], key) != 0) {
    strlcpy(lastKey[idx], key, sizeof lastKey[idx]);
    return true;
  }
  return false;
}

static void renderDiag(const View& v) {
  static uint32_t seen = 0xFFFFFFFF;
  static uint32_t seenOk = 0;
  uint32_t seq = gDiagSeq;
  if (!needFull && seq == seen && v.pktOk == seenOk) return;
  seen = seq; seenOk = v.pktOk;
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(C_AMBER, TFT_BLACK);
  tft.drawString("LINKED - NO DATA (diagnostics)", 4, 2, 2);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  uint32_t n = seq < 12 ? seq : 12;
  for (uint32_t i = 0; i < n; i++) tft.drawString(gDiag[i], 4, 22 + i * 16, 2);
  char b[48];
  snprintf(b, sizeof b, "ok:%u bad:%u  hold BOOT = menu", (unsigned)v.pktOk, (unsigned)v.pktBad);
  tft.setTextColor(C_GRAY, TFT_BLACK);
  tft.drawString(b, 4, 220, 2);
}

static void render(const View& v) {
  static bool inDiag = false;
  gBtnVisible = false;                               // set again below only if the MUTE button is actually drawn
#if !DEMO_MODE
  if (v.connected && v.mode == M_NODATA) { renderDiag(v); inDiag = true; needFull = false; return; }
#endif
  if (inDiag) { inDiag = false; needFull = true; }
  if (needFull) {
    tft.fillScreen(C_BG);
    tft.drawFastHLine(0, 192, 320, C_UNLIT);
  }
  char key[128];
  bool alert = v.mode == M_ALERT;
  uint16_t hot = v.muted ? C_GRAY : C_RED;               // muted detections: grey band label and arrow

  // 0: speed box
  switch (gInfo) {
    case IB_VOLT:    snprintf(key, sizeof key, "%d|V|%d|%d", alert, v.hasVolt, (int)(v.volt * 10 + 0.5f)); break;
    case IB_COMPASS: snprintf(key, sizeof key, "%d|C|%s", alert, v.heading.c_str()); break;
    default:
      if (gInfo >= IB_LOGO1) snprintf(key, sizeof key, "%d|L%d", alert, gInfo);
      else snprintf(key, sizeof key, "%d|S|%d|%d", alert, v.hasSpeed, v.speed);
  }
  if (dirty(0, key)) drawInfo(gInfo, alert, v.hasSpeed, v.speed, v.hasVolt, v.volt, v.heading);

  // 1: arrow
  int grp = alert ? arrowGroup(v.band) : AB_X;
  uint16_t acol = AC_RGB[gArrowCol[grp]];
  if (v.muted) acol = C_GRAY;
  snprintf(key, sizeof key, "%d|%c|%d|%d", alert, v.dir, v.muted, alert ? gArrowCol[grp] : 0);
  if (dirty(1, key)) drawArrow(alert && v.dir != 'N', v.dir, acol);

  // 2: label (band / camera / state)
  const char* label = ""; uint16_t lcol = C_GRAY;
  char lbuf[24];
  switch (v.mode) {
    case M_ALERT: label = v.band.c_str(); lcol = hot; break;
    case M_CAM:
      if (v.camKind == "SPEEDCAM") label = "SPEED CAM";
      else if (v.camKind == "REDLIGHT") label = "RED LIGHT";
      else label = "CAMERA";
      lcol = AC_RGB[gArrowCol[AB_CAM]]; break;
    case M_IDLE:   label = gArrowCol[AB_CLEAR] < AC_N ? "CLEAR" : ""; lcol = AC_RGB[gArrowCol[AB_CLEAR] < AC_N ? gArrowCol[AB_CLEAR] : 0]; break;
    case M_NODATA: label = "NO DATA"; lcol = C_GRAY; break;
    default:       label = v.linkOn ? "SEARCHING" : "LINK OFF"; lcol = C_GRAY; break;
  }
  snprintf(lbuf, sizeof lbuf, "%s", label);
  snprintf(key, sizeof key, "%d|%s|%d|%d|%d", v.mode, lbuf, v.muted, gArrowCol[AB_CAM], gArrowCol[AB_CLEAR]);
  if (dirty(2, key)) drawLabel(lbuf, lcol);

  // 3: big number (frequency / camera distance / battery volts)
  char big[16] = "", unit[8] = "";
  uint16_t fcol = v.muted ? RGB(150, 110, 0) : C_AMBER;
  if (v.mode == M_ALERT) {
    if (v.hasFreq) { snprintf(big, sizeof big, "%.3f", v.freq); strcpy(unit, "GHz"); }
    else if (v.laserId >= 0) { /* label already says LASER; no number to show */ }
  } else if (v.mode == M_CAM) {
    if (v.camDist >= 0) { snprintf(big, sizeof big, "%d", v.camDist); strcpy(unit, "ft"); }
  }
  if (v.mode == M_IDLE) {
    int frame = (int)(millis() / 80);
    bool wasScan = !needFull && lastKey[3][0] == 'S';
    snprintf(key, sizeof key, "S|%d", frame);
    if (dirty(3, key)) drawScan(frame, !wasScan);
  } else {
    snprintf(key, sizeof key, "%d|%s|%s|%d", v.mode, big, unit, v.muted);
    if (dirty(3, key)) drawFreq(big, unit, fcol);
  }

  // 4: signal bar (alerts) or speed limit (camera)
  char lim[16] = "";
  if (v.mode == M_CAM && v.camLimit > 0) snprintf(lim, sizeof lim, "LIMIT %d", v.camLimit);
  snprintf(key, sizeof key, "%d|%d|%s", v.mode, alert ? v.strength : 0, lim);
  if (dirty(4, key)) drawBar(alert, v.strength, lim, C_AMBER);

  // 5: status line (+ MUTE button while an alert is showing)
  const bool showBtn = MUTE_BUTTON && v.connected && (v.mode == M_ALERT || v.mode == M_CAM);
  gBtnVisible = showBtn;
  {                                                  // button state follows the user's presses, not the detector's flag
    static bool prevFlag = false;
    if (!showBtn) { gBtnMuted = false; prevFlag = v.muted; }
    else if (v.muted != prevFlag) { gBtnMuted = v.muted; prevFlag = v.muted; }   // changed on the detector itself: follow it
  }
  char st[64];
  char st2[48] = "";
  if (v.connected && v.mode == M_NODATA) {
    // Linked, but no telemetry decoded yet: show what we are getting so the cause is visible.
    snprintf(st, sizeof st, "linked - waiting for data   ok:%u bad:%u", (unsigned)v.pktOk, (unsigned)v.pktBad);
    snprintf(st2, sizeof st2, "%s", v.raw[0] ? v.raw : "(no packet received yet)");
  } else if (v.connected) {
    int n;
    if (showBtn) {                                   // short status: the right side of the strip holds the MUTE button
      n = snprintf(st, sizeof st, "linked");
      if (v.hasVolt) n += snprintf(st + n, sizeof st - n, "  %.1fV", v.volt);
      if (gPhone > 0) n += snprintf(st + n, sizeof st - n, "  +PHONE");
      if (v.extraAlerts > 0) n += snprintf(st + n, sizeof st - n, "  +%d more", v.extraAlerts);
    } else {
      n = snprintf(st, sizeof st, "R8W linked");
      if (v.hasVolt) n += snprintf(st + n, sizeof st - n, "   %.1fV", v.volt);
      if (!v.heading.empty()) n += snprintf(st + n, sizeof st - n, "   %s", v.heading.c_str());
      if (v.muted) n += snprintf(st + n, sizeof st - n, "   MUTED");
      if (gPhone > 0) n += snprintf(st + n, sizeof st - n, "   +PHONE");
      if (v.extraAlerts > 0) n += snprintf(st + n, sizeof st - n, "   +%d more", v.extraAlerts);
    }
    if (millis() - gCmdMs < 6000 && gCmdMs != 0)     // feedback for the last mute press
      snprintf(st2, sizeof st2, "%s  mute=%d", gRespMs >= gCmdMs ? gRespTxt : "sent...", v.muteVal);
  } else if (v.linkOn) {
    snprintf(st, sizeof st, "Looking for the R8W...");
  } else {
    snprintf(st, sizeof st, "Radar link off - hold BOOT for menu");
  }
  if (pairingActive() && !st2[0]) {                  // phone pairing mode (boot window or USB "!pair")
    int s = pairingSecsLeft();
    snprintf(st2, sizeof st2, "Pairing mode %d:%02d - pair the phone now", s / 60, s % 60);
  }
  snprintf(key, sizeof key, "%s|%s|%d|%d|%d", st, st2, showBtn, v.muted, gBtnMuted);
  if (dirty(5, key)) {
    drawStatus(st, v.connected ? C_GRAY : C_AMBER, st2);
    if (showBtn) drawMuteButton(gBtnMuted);
  }

  needFull = false;
}

#else   // T4S3
static bool menuOpen = false;            // mirrors the T4-S3 UI's menu state (for !ver)
static bool menuDirty = false;
static int NPICK = 0;
static uint8_t pickList[1];
static const char* infoName(int v) { return v < IB_N ? IB_NAME[v] : ""; }
static void queueDetectorCommand(const char* c);
static void cfgReply();
static void queueDetectorSetting(int idx, int val);   // defined below loop(); used by the UI
#include "t4s3_ui.h"
#endif  // !T4S3

// ------------------------------------------------------------------ setup / loop
// ------------------------------------------------------------------ USB serial settings commands (used by the PC tool)
// Every command starts with "!" and every reply line starts with "@". Examples: !get  !set bright 3  !set acol 2 4
static void cfgReply() {
  Serial.printf("@CFG bright=%d info=%d layout=%d link=%d acol=", gBright, gInfo, gLayout, gLinkEnabled ? 1 : 0);
  for (int i = 0; i < AB_N; i++) Serial.printf("%s%d", i ? "," : "", gArrowCol[i]);
#if T4S3
  Serial.printf(" bpct=%d orient=%d hud=%d colsrc=%d frame=%d", gBrightPct, (int)ui::gOrient, ui::gHud ? 1 : 0, ui::gColSrc, ui::gFrameCol);
#endif
  Serial.println();
}
// "aa:bb:cc:dd:ee:ff": exactly 17 characters, hex pairs separated by colons.
static inline bool isBtAddr(const char* s) {
  if (strlen(s) != 17) return false;
  for (int i = 0; i < 17; i++) {
    if (i % 3 == 2 ? s[i] != ':' : !isxdigit((unsigned char)s[i])) return false;
  }
  return true;
}
static bool serialCommand(const char* c) {
  char a[16] = "", k[16] = ""; int x = 0, y = 0;
  if (!strcmp(c, "ver")) {
    Serial.printf("@VER build=%s mode=%s board=%s menu=%d\n", FW_BUILD, DEMO_MODE ? "demo" : "real", T4S3 ? "t4s3" : "cyd", (int)menuOpen);
    return true;
  }
  if (!strcmp(c, "get")) { cfgReply(); return true; }
  if (!strcmp(c, "list")) {                                       // names for the pickers
    for (int i = 0; i < BR_N; i++) Serial.printf("@B %d %d%%\n", i, BR_PCT[i]);
    for (int i = 0; i < LY_N; i++) Serial.printf("@L %d %s\n", i, LY_NAME[i]);
    for (int i = 0; i < AC_N; i++) Serial.printf("@C %d %s\n", i, AC_NAME[i]);
    for (int i = 0; i < AB_N; i++) Serial.printf("@A %d %s\n", i, AB_NAME[i]);
    for (int i = 0; i < IB_BASIC; i++) Serial.printf("@I %d %s\n", i, IB_NAME[i]);
    for (int i = 0; i < NPICK; i++) Serial.printf("@I %d %s\n", pickList[i], infoName(pickList[i]));
    Serial.println("@END list");
    return true;
  }
#if T4S3
  if (!strcmp(c, "calib")) { Serial.println("@OK not needed: this touch screen is factory calibrated"); return true; }
  if (ui::command(c)) return true;                                // !shot, !shotrows, !touchlog, !ui, !set orient/hud/...
#else
  if (!strcmp(c, "calib")) {                                      // touch calibration, started from the PC tool
    Serial.println("@OK calibrating: follow the display (tap the 4 crosses, then Done)");
    runTouchCalibration();
    if (menuOpen) tft.setRotation(menuRotation()); else applyOrientation();
    needFull = true; menuDirty = true;
    dg::log("[pc] touch calibration run");
    Serial.println("@OK calibration finished");
    return true;
  }
#endif
#if !DEMO_MODE
  if (!strncmp(c, "cmd ", 4) && strlen(c + 4) < sizeof gCmdTxt) {   // send a raw command to the detector, e.g. !cmd BTreqSETC:53=5
    strlcpy((char*)gCmdTxt, c + 4, sizeof gCmdTxt); gCmdReq = true; Serial.println("@OK queued"); return true;
  }
  if (!strcmp(c, "settings")) { gSetReq = true; Serial.println("@OK reading settings"); return true; }
  if (!strncmp(c, "det ", 4) && isBtAddr(c + 4)) {          // pick the detector by address, e.g. !det aa:bb:cc:dd:ee:ff
    Preferences p;
    if (p.begin("r8relay", false)) { p.putString("addr", c + 4); p.putUChar("atype", 1); p.putString("name", ""); p.end(); }
    Serial.println("@OK detector set, rebooting"); Serial.flush(); delay(100); ESP.restart(); return true;
  }
  if (!strcmp(c, "finddet")) { gFindDetReq = true; Serial.println("@OK forgetting saved detector, restarting"); return true; }
  if (!strcmp(c, "scan")) { gScanReq = true; Serial.println("@OK scanning 6s"); return true; }
#endif
#if DEMO_MODE
  if (sscanf(c, "demo %d", &x) == 1 && x >= -1 && x < 56) { gDemoPin = x; Serial.printf("@OK demo %d\n", x); return true; }
#endif
#if DEMO_MODE
  if (!strncmp(c, "alert", 5)) { strlcpy(gDemoAlert, c[5] == ' ' ? c + 6 : "", sizeof gDemoAlert); Serial.println("@OK"); return true; }
#endif
  if (!strcmp(c, "pair") || sscanf(c, "pair %d", &x) == 1) {      // phone pairing mode: "!pair" 2 min, "!pair <s>", "!pair 0" ends it
    if (!strcmp(c, "pair")) x = (int)(PAIR_MENU_MS / 1000);
    if (x < 0 || x > 600) { Serial.println("@ERR pair 0..600"); return true; }
    if (x == 0) pairingClose("USB"); else pairingOpen((uint32_t)x * 1000, "USB");
    Serial.printf("@OK pairing %s %ds\n", pairingActive() ? "open" : "closed", pairingSecsLeft());
    return true;
  }
  if (!strcmp(c, "forgetphones")) {                               // delete every phone bond; the detector's stays
    gForgetReq = true;
#if DEMO_MODE
    gForgetReq = false; gPhoneBonds = 0;
#endif
    Serial.println("@OK forgetting phones");
    return true;
  }
#if !DEMO_MODE && RELAY
  if (!strcmp(c, "bonds")) { relayPrintBonds(); return true; }
#endif
#if DRIVE_LOG
  if (!strcmp(c, "drivelog")) { dg::driveDump(); return true; }
  if (!strcmp(c, "drivelog clear")) { dg::driveFlush(true); LittleFS.remove("/drive.old"); LittleFS.remove("/drive.log"); Serial.println("@OK drive log cleared"); return true; }
#endif
  if (!strcmp(c, "reboot")) { Serial.println("@OK rebooting"); Serial.flush(); delay(100); ESP.restart(); return true; }
  if (!strcmp(c, "clearlog")) { dg::rCount = 0; memset(dg::rLog, 0, sizeof dg::rLog); dg::log("[diag] log cleared from PC"); Serial.println("@OK"); return true; }
  if (sscanf(c, "set %15s %d %d", k, &x, &y) >= 2) {
    bool ok = true;
#if T4S3
    if (!strcmp(k, "bright") && x >= 0 && x < BR_N) {
      gBright = x; gBrightPct = BR_PCT[x]; prefs.putUChar("bright", (uint8_t)gBright); prefs.putUChar("bpct", (uint8_t)gBrightPct);
      applyBrightness();
    }
#else
    if (!strcmp(k, "bright") && x >= 0 && x < BR_N) { gBright = x; prefs.putUChar("bright", (uint8_t)gBright); applyBrightness(); }
#endif
    else if (!strcmp(k, "info") && x >= 0 && x < IB_N + NBRANDS) { gInfo = x; prefs.putUChar("ibox", (uint8_t)gInfo); }
    else if (!strcmp(k, "layout") && x >= 0 && x < LY_N) {
      gLayout = x; prefs.putUChar("layout", (uint8_t)gLayout);
#if T4S3
      ui::setLayout(x);                  // 0 landscape, 1 landscape flipped, 2 HUD, 3 HUD flipped (same meaning as the CYD)
#else
      if (menuOpen) tft.setRotation(menuRotation()); else applyOrientation();
#endif
    }
    else if (!strcmp(k, "link") && (x == 0 || x == 1)) setLinkEnabled(x == 1);
    else if (!strcmp(k, "acol") && x >= 0 && x < AB_N && y >= 0 && y <= (x == AB_CLEAR ? AC_N : AC_N - 1)) {
      gArrowCol[x] = (uint8_t)y; prefs.putBytes("acol", gArrowCol, AB_N);
#if T4S3
      ui::requestRebuild();
#endif
    }
    else ok = false;
    if (!ok) { Serial.println("@ERR bad value"); return true; }
    needFull = true; menuDirty = true;
    dg::log("[pc] set %s %d %d", k, x, y);
    Serial.println("@OK"); cfgReply();
    return true;
  }
  (void)a;
  return false;
}

static bool diagLinkUp() { Guard gd; return g.connected; }
static int diagPhones() { return (int)gPhone; }
static void diagStats(uint32_t& ok, uint32_t& bad) { Guard gd; ok = g.pktOk; bad = g.pktBad; }

void setup() {
#if T4S3
  Serial.setTxBufferSize(4096);   // HWCDC default 256 B ring drops bytes on dumps
#endif
  Serial.begin(115200);
#if T4S3
  Serial.setTxTimeoutMs(0);               // USB serial: never stall when no computer is attached
#endif
  gLock = xSemaphoreCreateMutex();
  dg::begin();
  dg::cmdFn = serialCommand; dg::linkUpFn = diagLinkUp; dg::phonesFn = diagPhones; dg::statsFn = diagStats;

#if !T4S3
  pinMode(21, OUTPUT);          // CYD backlight
  digitalWrite(21, HIGH);
#endif

  pinMode(BOOT_BUTTON_PIN, INPUT_PULLUP);
#if !T4S3
  xt::begin();                            // touch controller pins
#endif
  prefs.begin("r8cyd", false);
#if !T4S3
  xt::loadCal(prefs);                     // stored touch calibration, if any
#endif
  {
    int ly = prefs.getUChar("layout", 255);                          // new setting; older firmware stored "mirror"
    if (ly >= LY_N) ly = prefs.getBool("mirror", HUD_MIRROR_DEFAULT) ? LY_HUD : LY_NORMAL;
    gLayout = ly;
  }
#if !T4S3
  buildPickList();
#endif
  { int ib = prefs.getUChar("ibox", IB_SPEED); gInfo = (ib >= 0 && ib < IB_N + NBRANDS) ? ib : IB_SPEED; }
  {
    uint8_t ac[AB_N];
    const size_t got = prefs.getBytes("acol", ac, AB_N);          // older firmware saved 6 values: keep them, Clear text stays default
    if (got == AB_N || got == AB_N - 1) {
      bool okc = true;
      for (size_t i = 0; i < got; i++) if (ac[i] > (i == AB_CLEAR ? AC_N : AC_N - 1)) okc = false;
      if (okc) memcpy(gArrowCol, ac, got);
    }
  }

  int b = prefs.getUChar("bright", (uint8_t)(BR_N - 1));
  gBright = (b >= 0 && b < BR_N) ? b : BR_N - 1;
#if T4S3
  { int bp = prefs.getUChar("bpct", BR_PCT[gBright]); gBrightPct = (bp >= 5 && bp <= 100) ? bp : 100; }
  {                                       // the detector's display settings as last read, until it is read again
    uint8_t b1[256];
    size_t n = prefs.getBytes("set1", b1, sizeof b1);
    if (n > 0 && n <= sizeof b1) {
      r8::DetSettings d = r8::parseSettings1(std::string((const char*)b1, n));
      if (d.valid) { Guard gd; g.det = d; g.detSeq++; }
    }
  }
  ui::begin();                            // panel, LVGL, first screen
#if DEMO_MODE
  demoSettings();
#endif
#else
  tft.init();
  applyOrientation();
  tft.fillScreen(C_BG);
  ledcSetup(BL_CH, 5000, 8);              // PWM the backlight pin for brightness control
  ledcAttachPin(BL_PIN, BL_CH);
#endif
  applyBrightness();

#if !DEMO_MODE
  xTaskCreatePinnedToCore(bleTask, "ble", 8192, nullptr, 1, nullptr, 0);
#endif
}

#if T4S3
// On-screen MUTE / LOCK OUT. Writes reach the detector only when built with -DUI_DETECTOR_WRITES=1; otherwise the
// command is logged and nothing is sent.
#ifndef UI_DETECTOR_WRITES
#define UI_DETECTOR_WRITES 0
#endif
static void queueDetectorCommand(const char* c) {
#if UI_DETECTOR_WRITES && !DEMO_MODE
  if (gCmdReq) { dlog("[ui] busy, dropped %s", c); return; }
  strlcpy((char*)gCmdTxt, c, sizeof gCmdTxt);
  gCmdMs = millis();
  gCmdReq = true;
  dlog("[ui] queued %s", c);
#else
  dlog("[ui] would send %s (UI_DETECTOR_WRITES=0)", c);
#endif
}

// Detector settings writes (BTreqSETC) are always allowed from the UI: the format is verified on hardware and the
// change is visible on the detector itself. MUTE / LOCK OUT stay behind UI_DETECTOR_WRITES until tested.
static void queueDetectorSetting(int idx, int val) {
#if !DEMO_MODE
  if (gCmdReq) { dlog("[ui] busy, dropped setting %d", idx); return; }
  snprintf((char*)gCmdTxt, sizeof gCmdTxt, "BTreqSETC:%d=%d", idx, val);
  gCmdMs = millis();
  gCmdReq = true;
  dlog("[ui] queued %s", (const char*)gCmdTxt);
#endif
}

void loop() {
#if DEMO_MODE
  demoFeed();
#endif
  dg::serialPoll();
  dg::wifiPoll();
  dg::driveFlush();
#if !DEMO_MODE && RELAY
  relayPoll();
#endif
  View v = buildView();
  ui::loop(v);                // screen switching, live values, lv_timer_handler()
  delay(5);
}
#else
void loop() {
#if DEMO_MODE
  demoFeed();
#endif
  pollButton();
  pollTouch();
  dg::serialPoll();
  dg::wifiPoll();
  dg::driveFlush();
#if !DEMO_MODE && RELAY
  relayPoll();
#endif
  View v = buildView();
#if MENU_CLOSE_ON_ALERT
  if (menuOpen && (v.mode == M_ALERT || v.mode == M_CAM)) closeMenu();   // never hide a warning
#endif
  if (menuOpen) renderMenu(v);
  else render(v);
  delay(50);
}
#endif
