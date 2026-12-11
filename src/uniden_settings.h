// uniden_settings.h - the display-related part of the detector's Settings1 characteristic (2d86686a-...).
// Byte offsets of the settings the display uses (see docs/TECHNICAL.md). 0xff = item not supported by this model:
// the default below is kept. Pure C++ so it can be tested on a PC.
#pragma once
#include <cstdint>
#include <string>

namespace r8 {

// Settings1 byte offsets used by the display.
enum : uint16_t {
  S_CITY_MODE = 1,        // Highway, City, Auto, Advanced
  S_GPS = 7,              // Off, On  (lockouts are GPS lockouts)
  S_LASER_GUN_ID = 19,    // Off, On: show which laser gun
  S_MUTE_MEM_OPT = 49,    // Mute Memory Option: X & K, X & K & Ka (Ka also enables MRCD lockouts)
  S_BG_COLOR = 53,        // Blue, Amber, Green, Pink, Gray, Red, White, Violet
  S_ARROW_X = 54,         // 54..58 arrow colour: X, K, MRCD, Gatso, Ka   (Red, Blue, Green, Orange, Yellow, White, Violet)
  S_BANDCOL_X = 59,       // 59..63 band text colour: X, K, MRCD, Gatso, Ka (Signal, Red, Blue, ..., Violet, Arrow)
  S_DISPLAY_MODE = 64,    // Scan Display, Mode Display, Time Display
  S_SCAN_ICON = 65,       // Off, On
  S_LEFT_DISPLAY = 66,    // Speed, Speed + Compass, Compass, Voltage, Altitude
  S_SPEED_UNIT = 68,      // mph, km/h
  S_LASER_ARROW_F = 126,  // Front Laser Arrow Color
  S_LASER_ARROW_R = 127,  // Rear Laser Arrow Color
  S_REAR_ARROW_X = 128,   // 128..132 rear arrow colour: X, K, MRCD, Gatso, Ka
};

// Band groups in Uniden's settings order.
enum BandGrp : uint8_t { BG_X = 0, BG_K, BG_MRCD, BG_GATSO, BG_KA, BG_LASER, BG_N };

// Colour palettes, as RGB888. Names match R/Tach.
static const uint32_t BG_PALETTE[8] = {0x2A7FFF, 0xFFB000, 0x2FD35A, 0xFF5FB4, 0xA8A8A8, 0xFF2A1E, 0xFFFFFF, 0xA35BFF};
static const char* const BG_NAMES[8] = {"Blue", "Amber", "Green", "Pink", "Gray", "Red", "White", "Violet"};
static const uint32_t ARROW_PALETTE[7] = {0xFF2A1E, 0x2A7FFF, 0x2FD35A, 0xFF8A00, 0xFFDC00, 0xFFFFFF, 0xA35BFF};
static const char* const ARROW_NAMES[7] = {"Red", "Blue", "Green", "Orange", "Yellow", "White", "Violet"};
static const char* const CITY_NAMES[4] = {"Highway", "City", "Auto", "Advanced"};   // as the detector shows them
static const char* const DISPMODE_NAMES[3] = {"Scan", "Mode", "Time"};
static const char* const LEFT_NAMES[5] = {"Speed", "Speed+Compass", "Compass", "Voltage", "Altitude"};

enum { BANDCOL_SIGNAL = 0, BANDCOL_ARROW = 8 };   // band text colour: 1..7 = ARROW_PALETTE[v-1]
enum { DM_SCAN = 0, DM_MODE = 1, DM_TIME = 2 };
enum { LD_SPEED = 0, LD_SPEED_COMPASS = 1, LD_COMPASS = 2, LD_VOLTAGE = 3, LD_ALTITUDE = 4 };

struct DetSettings {
  bool valid = false;               // false until Settings1 has been read once
  uint8_t cityMode = 2;             // Auto
  uint8_t bgColor = 5;              // Red
  uint8_t arrow[5] = {0, 4, 0, 0, 1};        // X red, K yellow, MRCD red, Gatso red, Ka blue (R8W factory look)
  uint8_t bandCol[5] = {0, 0, 0, 0, 0};      // Signal
  uint8_t rearArrow[5] = {0xff, 0xff, 0xff, 0xff, 0xff};   // 0xff = same as front
  uint8_t laserArrowF = 0, laserArrowR = 0xff;
  uint8_t displayMode = DM_MODE;    // R8 factory defaults: Mode display, Scan Icon off
  bool scanIcon = false;
  uint8_t leftDisplay = LD_SPEED;
  bool kmh = false;
  bool gps = true;                  // GPS on: needed for lock-outs (mute memory)
  bool lockKa = false;              // Mute Memory Option = X & K & Ka: Ka and MRCD can be locked out too
  bool laserGunId = false;          // show the laser gun's name
};

inline bool setByte(const std::string& s, size_t i, uint8_t limit, uint8_t& out) {
  if (i >= s.size()) return false;
  uint8_t v = (uint8_t)s[i];
  if (v == 0xff || v >= limit) return false;   // not supported / out of range: keep the default
  out = v;
  return true;
}

// Parse what we can; anything missing or 0xff keeps its default.
inline DetSettings parseSettings1(const std::string& s) {
  DetSettings d;
  if (s.size() < 70) return d;
  d.valid = true;
  setByte(s, S_CITY_MODE, 4, d.cityMode);
  setByte(s, S_BG_COLOR, 8, d.bgColor);
  for (int i = 0; i < 5; i++) {
    setByte(s, S_ARROW_X + i, 7, d.arrow[i]);
    setByte(s, S_BANDCOL_X + i, 9, d.bandCol[i]);
    setByte(s, S_REAR_ARROW_X + i, 7, d.rearArrow[i]);
  }
  setByte(s, S_LASER_ARROW_F, 7, d.laserArrowF);
  setByte(s, S_LASER_ARROW_R, 7, d.laserArrowR);
  setByte(s, S_DISPLAY_MODE, 3, d.displayMode);
  uint8_t v;
  if (setByte(s, S_SCAN_ICON, 2, v)) d.scanIcon = v == 1;
  setByte(s, S_LEFT_DISPLAY, 5, d.leftDisplay);
  if (setByte(s, S_SPEED_UNIT, 2, v)) d.kmh = v == 1;
  if (setByte(s, S_GPS, 2, v)) d.gps = v == 1;
  if (setByte(s, S_MUTE_MEM_OPT, 2, v)) d.lockKa = v == 1;
  if (setByte(s, S_LASER_GUN_ID, 2, v)) d.laserGunId = v == 1;
  return d;
}

// Band name as sent by the detector (upper case: X K KA "K POP" "KA POP" LASER MRCD MRCT RT3 RT4) -> settings group.
inline BandGrp bandGroup(const std::string& b) {
  if (b == "X") return BG_X;
  if (b == "K" || b == "K POP") return BG_K;
  if (b == "KA" || b == "KA POP") return BG_KA;
  if (b == "MRCD" || b == "MRCT") return BG_MRCD;
  if (b == "RT3" || b == "RT4") return BG_GATSO;
  if (b == "LASER") return BG_LASER;
  return BG_X;
}

// Can this band be locked out (mute memory) with the detector's current settings? Lock-outs are GPS based; X and K
// always, Ka and MRCD only with Mute Memory = X & K & Ka; laser and Gatso never.
inline bool canLockOut(const DetSettings& d, const std::string& band) {
  if (!d.gps) return false;
  BandGrp g = bandGroup(band);
  if (g == BG_X || g == BG_K) return true;
  if (g == BG_KA || band == "MRCD") return d.lockKa;
  return false;
}

// Lock-out command argument: frequency string with the dot removed and the last digit dropped ("24.1500" -> "24150");
// MRCD adds 5000. Empty if the frequency can't be used.
inline std::string lockoutCode(const std::string& band, const std::string& freq) {
  std::string d;
  bool dot = false;
  for (char c : freq) {
    if (c == '.') { dot = true; continue; }
    if (c < '0' || c > '9') return std::string();
    d.push_back(c);
  }
  if (!dot || d.size() < 2 || d.size() > 9) return std::string();   // from the BLE packet: bound it before converting
  d.pop_back();
  if (band == "MRCD") {
    long n = 0;
    for (char c : d) n = n * 10 + (c - '0');
    n += 5000;
    d = std::to_string(n);
  }
  return d;
}

}  // namespace r8
