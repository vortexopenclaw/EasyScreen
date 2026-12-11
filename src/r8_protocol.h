// r8_protocol.h
// Parser for the Uniden R8 / R8W BLE text protocol.
// Pure C++ (no Arduino dependencies) so it can be unit-tested on a PC.
//
// Protocol reference: https://github.com/JeremyWhittaker/unidenr8_bluetooth/blob/main/docs/PROTOCOL.md
//
//   Telemetry (notifies ~1/s):  "12.1&0&W,0,193,C&0&12&D&D"
//       f0 voltage | f1 camera warning ("0" or "SPEEDCAM,<ft>,<limit>")
//       f2 "heading,speed,altitude,status" | f3..f6 undecoded
//   Alerts (notifies on change, full snapshot): "1,00,KA,3,33,33.7850,R,1&0&0&0"
//       slots separated by '&'; each slot is "0" (empty) or
//       active,id,band,strength(1-8),rawSignal,freqOrLaserId,direction(F/S/R),mute
#pragma once

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace r8 {

static const char* const UUID_DATA_SERVICE = "18424398-7cbc-11e9-8f9e-2a86e4085a59";
static const char* const UUID_TELEMETRY    = "6c290d2e-1c03-aca1-ab48-a9b908bae79e";
static const char* const UUID_ALERTS       = "6eb675ab-8bd1-1b9a-7444-621e52ec6823";

// ---------------------------------------------------------------- helpers
inline std::vector<std::string> split(const std::string& s, char sep) {
  std::vector<std::string> out;
  std::string cur;
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] == sep) { out.push_back(cur); cur.clear(); }
    else cur.push_back(s[i]);
  }
  out.push_back(cur);
  return out;
}

// Strip NULs, CR/LF and surrounding spaces.
inline std::string cleanup(const std::string& in) {
  size_t b = 0, e = in.size();
  while (e > b && (in[e - 1] == '\0' || in[e - 1] == '\r' || in[e - 1] == '\n' || in[e - 1] == ' ')) e--;
  while (b < e && in[b] == ' ') b++;
  return in.substr(b, e - b);
}

inline bool toInt(const std::string& s, int& out) {
  if (s.empty() || s.size() > 9) return false;
  size_t i = (s[0] == '-') ? 1 : 0;
  if (i >= s.size()) return false;
  for (size_t j = i; j < s.size(); j++)
    if (!isdigit((unsigned char)s[j])) return false;
  out = atoi(s.c_str());
  return true;
}

inline bool toFloat(const std::string& s, float& out) {
  if (s.empty() || s.size() > 12) return false;
  bool digit = false;
  for (size_t j = 0; j < s.size(); j++) {
    char c = s[j];
    if (isdigit((unsigned char)c)) digit = true;
    else if (c != '.' && !(c == '-' && j == 0)) return false;   // rejects nan/inf/hex/exponents
  }
  if (!digit) return false;
  char* end = nullptr;
  double d = strtod(s.c_str(), &end);
  if (end == s.c_str() || *end != '\0') return false;
  out = (float)d;
  return true;
}

inline std::string upper(const std::string& s) {
  std::string o = s;
  for (size_t i = 0; i < o.size(); i++) o[i] = (char)toupper((unsigned char)o[i]);
  return o;
}

inline bool isCompass(const std::string& s) {
  static const char* const pts[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
  for (size_t i = 0; i < 8; i++) if (s == pts[i]) return true;
  return false;
}

inline bool isKindName(const std::string& s) {
  if (s.empty() || s.size() > 12) return false;
  for (size_t i = 0; i < s.size(); i++) if (s[i] < 'A' || s[i] > 'Z') return false;
  return true;
}

// ---------------------------------------------------------------- telemetry
struct Telemetry {
  bool hasVoltage = false;  float voltage = 0;
  bool camActive = false;   std::string camKind;  int camDistFt = -1;  int camLimit = -1;
  bool hasHeading = false;  std::string heading;                 // N, NE, ... NW
  bool hasSpeed = false;    int speed = 0;                       // unit unverified; upstream reads as mph
  bool hasAltitude = false; int altitude = 0;                    // feet (only with a GPS fix)
  bool gpsLocked = false;
};

// Returns false if the packet is too short to be telemetry (R8W sends 7 fields; shorter packets from other models are
// accepted and whatever is present is used).
inline bool parseTelemetry(const std::string& raw, Telemetry& t) {
  t = Telemetry();
  std::vector<std::string> f = split(cleanup(raw), '&');
  if (f.size() < 3) return false;

  float v;
  if (toFloat(f[0], v) && v > 0 && v < 40) { t.hasVoltage = true; t.voltage = v; }

  if (!f[1].empty() && f[1] != "0") {
    t.camActive = true;
    std::vector<std::string> p = split(f[1], ',');
    int d, lim;
    if (p.size() == 3 && isKindName(p[0]) && toInt(p[1], d) && d >= 0 && toInt(p[2], lim) && lim >= 0) {
      t.camKind = p[0]; t.camDistFt = d; t.camLimit = lim;
    }
  }

  std::vector<std::string> g = split(f[2], ',');
  if (g.size() == 4) {
    // Without a fix (status not "C") the R8W sends 0,0,0 placeholders, e.g. "0,0,0,D". Show "---" like the
    // detector does, not a fake 0 mph.
    t.gpsLocked = (g[3] == "C");
    if (t.gpsLocked && isCompass(g[0])) { t.hasHeading = true; t.heading = g[0]; }
    int sp;
    if (t.gpsLocked && toInt(g[1], sp) && sp >= 0 && sp < 300) { t.hasSpeed = true; t.speed = sp; }
    int al;
    if (t.gpsLocked && toInt(g[2], al) && al > -2000 && al < 30000) { t.hasAltitude = true; t.altitude = al; }
  }
  return true;
}

// ---------------------------------------------------------------- alerts
struct Alert {
  std::string band;          // upper-case: X K KA "K POP" "KA POP" LASER MRCD MRCT RT3 RT4
  int strength = 0;          // 1..8
  bool hasFreq = false;  float freqGhz = 0;
  int laserId = -1;
  std::string freqStr;       // field 5 as sent ("24.1500"), used for the lock-out command
  char dir = 'F';            // F / S / R, or N = none (models without direction, e.g. R4)
  bool muted = false;
  int muteVal = -1;          // raw mute field from the detector (muted = 2..6), -1 if absent
  int alertId = 0;           // field 1 (hex). Laser with jammers: 02 = jamming, 01 = not jamming
  bool hasRcv = false;       // field 8, only sent when laser jammers are connected
  int rcv = 0;               // 0 = armed, -1 = receive only (disarmed until re-armed), >0 = seconds left (assumed)
};

struct AlertSnapshot {
  bool ok = false;           // false if any slot could not be read
  std::vector<Alert> alerts;
};

inline bool isKnownBand(const std::string& b) {
  static const char* const bands[] = {"X", "K", "KA", "K POP", "KA POP", "LASER", "MRCD", "MRCT", "RT3", "RT4"};
  for (size_t i = 0; i < 10; i++) if (b == bands[i]) return true;
  return false;
}

inline bool isFreqBand(const std::string& b) {
  return b == "X" || b == "K" || b == "KA" || b == "K POP" || b == "KA POP";
}

// Returns true only if every slot was readable. On false, the caller should keep
// showing the previous snapshot rather than treat the failure as "all clear".
inline bool parseAlerts(const std::string& raw, AlertSnapshot& out) {
  out = AlertSnapshot();
  std::string s = cleanup(raw);
  if (s.empty()) return false;
  bool ok = true;
  std::vector<std::string> slots = split(s, '&');
  for (size_t i = 0; i < slots.size(); i++) {
    const std::string& seg = slots[i];
    if (seg == "0") continue;                       // empty slot
    std::vector<std::string> f = split(seg, ',');
    if (f.size() < 6 || f[0] != "1") { ok = false; continue; }

    Alert a;
    a.band = upper(f[2]);
    if (!isKnownBand(a.band)) { ok = false; continue; }

    int st, rawSig;
    if (!toInt(f[3], st) || st < 1 || st > 8) { ok = false; continue; }
    if (!toInt(f[4], rawSig)) { ok = false; continue; }
    a.strength = st;

    // Direction F / S / R. Anything else means "no direction": a real R8W laser alert sends "0" here
    // ("1,01,LASER,8,0,1,0,1"), so an unknown value must not make the whole alert unreadable.
    if (f.size() >= 7 && f[6].size() == 1 && (f[6][0] == 'F' || f[6][0] == 'S' || f[6][0] == 'R')) a.dir = f[6][0];
    else a.dir = 'N';                               // no direction reported: show no arrow

    a.freqStr = f[5];
    // Field 5 meaning depends on band; never guess a frequency for other bands.
    if (isFreqBand(a.band)) {
      float fr;
      if (toFloat(f[5], fr) && fr > 1.0f && fr < 100.0f) { a.hasFreq = true; a.freqGhz = fr; }
    } else if (a.band == "LASER") {
      int id;
      if (toInt(f[5], id) && id >= 0 && id < 100) a.laserId = id;
    }

    int m;
    if (f.size() > 7 && toInt(f[7], m)) { a.muted = (m >= 2 && m <= 6); a.muteVal = m; }
    if (f[1].size() == 2 && isxdigit((unsigned char)f[1][0]) && isxdigit((unsigned char)f[1][1]))
      a.alertId = (int)strtol(f[1].c_str(), nullptr, 16);
    if (f.size() > 8 && toInt(f[8], m) && m >= -1 && m < 100000) { a.hasRcv = true; a.rcv = m; }

    out.alerts.push_back(a);
  }
  // The R9W sends eight slots (two groups of four, apparently one per antenna), so one signal can appear two or three
  // times. Same band within 3 MHz = one signal: keep the strongest copy, and its lock-out / mute state if any copy has it.
  for (size_t i = 0; i < out.alerts.size(); i++)
    for (size_t j = i + 1; j < out.alerts.size();) {
      Alert& x = out.alerts[i]; const Alert& y = out.alerts[j];
      bool same = x.band == y.band && (x.hasFreq && y.hasFreq ? fabsf(x.freqGhz - y.freqGhz) < 0.0031f
                                                              : (!x.hasFreq && !y.hasFreq && x.laserId == y.laserId));
      if (!same) { j++; continue; }
      int mv = (x.muteVal == 3 || x.muteVal == 4) ? x.muteVal : (y.muteVal == 3 || y.muteVal == 4) ? y.muteVal
               : (x.muteVal >= y.muteVal ? x.muteVal : y.muteVal);
      if (y.strength > x.strength) { int keepMv = mv; x = y; x.muteVal = keepMv; } else x.muteVal = mv;
      x.muted = x.muteVal >= 2 && x.muteVal <= 6;
      out.alerts.erase(out.alerts.begin() + j);
    }
  out.ok = ok;
  return ok;
}

// True if any slot is something other than an empty "0" slot. Used when parsing failed: an alert we can't read
// must still be shown (as a generic ALERT) rather than silently treated as all clear.
inline bool hasActiveSlot(const std::string& raw) {
  std::vector<std::string> slots = split(cleanup(raw), '&');
  for (size_t i = 0; i < slots.size(); i++) if (!slots[i].empty() && slots[i] != "0") return true;
  return false;
}

// ---------------------------------------------------------------- display helpers
inline std::string prettyBand(const std::string& b) {
  if (b == "KA") return "Ka";
  if (b == "KA POP") return "Ka POP";
  if (b == "LASER") return "LASER";
  return b;
}

// Index of the strongest alert (first wins ties), or -1.
inline int primaryAlert(const AlertSnapshot& s) {
  int best = -1, bestStr = 0;
  for (size_t i = 0; i < s.alerts.size(); i++)
    if (s.alerts[i].strength > bestStr) { bestStr = s.alerts[i].strength; best = (int)i; }
  return best;
}

}  // namespace r8
