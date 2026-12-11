// t4s3_lvgl.cpp - see t4s3_lvgl.h. Adapted from kennygarreau/v1g2-t4s3 src/LV_Helper.cpp (MIT, Copyright (c) 2024
// Kenny Garreau) / LilyGO LV_Helper (MIT, Copyright (c) 2023 Shenzhen Xin Yuan Electronic Technology Co., Ltd,
// author Lewis He). MIT notice: Permission is hereby granted, free of charge, to any person obtaining a copy of this
// software ... The above copyright notice and this permission notice shall be included in all copies or substantial
// portions of the Software. (Full text: lib_t4s3/LilyGo-AMOLED/LICENSE and https://github.com/kennygarreau/v1g2-t4s3.)
#if defined(T4S3) && T4S3
#include "t4s3_lvgl.h"
#include <LilyGo_AMOLED.h>
#include <esp_heap_caps.h>

namespace t4 {

static LilyGo_Class panel;
static lv_disp_draw_buf_t drawBuf;
static lv_disp_drv_t dispDrv;
static lv_indev_drv_t indevDrv;
static lv_disp_t* disp = nullptr;
static lv_color_t *buf1 = nullptr, *buf2 = nullptr;
static int W = 600, H = 450;
static bool gMirror = false;
static Orient gOrient = O_LAND;
volatile bool touchLog = false;

// Shadow copy of what LVGL drew (logical, un-mirrored orientation) and a frozen copy for "!shot".
static const int MAXPIX = 600 * 450;
static uint16_t* shadow = nullptr;
static uint16_t* frozen = nullptr;
static int fW = 0, fH = 0;

uint8_t libRotation(Orient o) {
  // LilyGo_Class::setRotation on the 2.41" board: 0 and 2 are landscape (600x450), 1 and 3 portrait (450x600).
  // It also sets the touch controller's swap/mirror so getPoint() returns coordinates in the same orientation.
  switch (o) {
    case O_LAND_FLIP: return 2;
    case O_PORT:      return 1;
    case O_PORT_FLIP: return 3;
    default:          return 0;
  }
}

static void flushCb(lv_disp_drv_t* d, const lv_area_t* a, lv_color_t* px) {
  const int w = a->x2 - a->x1 + 1, h = a->y2 - a->y1 + 1;
  uint16_t* p = (uint16_t*)px;
  if (shadow) {
    for (int r = 0; r < h; r++) memcpy(shadow + (size_t)(a->y1 + r) * W + a->x1, p + (size_t)r * w, (size_t)w * 2);
  }
  int x1 = a->x1;
  if (gMirror) {                        // HUD: flip left-right so the windshield reflection reads correctly
    for (int r = 0; r < h; r++) {
      uint16_t* row = p + (size_t)r * w;
      for (int i = 0, j = w - 1; i < j; i++, j--) { uint16_t t = row[i]; row[i] = row[j]; row[j] = t; }
    }
    x1 = W - 1 - a->x2;
  }
  panel.pushColors((uint16_t)x1, (uint16_t)a->y1, (uint16_t)w, (uint16_t)h, p);
  lv_disp_flush_ready(d);
}

// The RM690B0 needs even start and odd end coordinates. Mirrored areas stay even/odd because W is even.
static void rounderCb(lv_disp_drv_t*, lv_area_t* a) {
  if (a->x1 & 1) a->x1--;
  if (!(a->x2 & 1)) a->x2++;
  if (a->y1 & 1) a->y1--;
  if (!(a->y2 & 1)) a->y2++;
}

static void touchCb(lv_indev_drv_t*, lv_indev_data_t* data) {
  static int16_t lx = 0, ly = 0;
  static bool wasDown = false;
  static uint32_t lastLog = 0;
  int16_t x = 0, y = 0;
  uint8_t n = panel.getPoint(&x, &y, 1);
  if (n) {
    int16_t rx = x, ry = y;
    if (gMirror) x = (int16_t)(W - 1 - x);
    if (x < 0) x = 0; if (x >= W) x = W - 1;
    if (y < 0) y = 0; if (y >= H) y = H - 1;
    lx = x; ly = y;
    if (touchLog && (!wasDown || millis() - lastLog >= 100)) {
      lastLog = millis();
      Serial.printf("[touch] %s raw=(%d,%d) lvgl=(%d,%d) screen=%dx%d orient=%d mirror=%d\n", wasDown ? "move" : "DOWN",
                    rx, ry, x, y, W, H, (int)gOrient, (int)gMirror);
    }
    wasDown = true;
    data->state = LV_INDEV_STATE_PR;
  } else {
    if (wasDown && touchLog) Serial.printf("[touch] UP at lvgl=(%d,%d)\n", lx, ly);
    wasDown = false;
    data->state = LV_INDEV_STATE_REL;
  }
  data->point.x = lx;
  data->point.y = ly;
}

static void applyRes() {
  panel.setRotation(libRotation(gOrient));
  W = panel.width(); H = panel.height();
  if (W <= 0 || H <= 0 || W * H > MAXPIX) { W = 600; H = 450; }
}

bool begin(Orient o, bool mirror) {
  // Always the 2.41" T4-S3: the library's auto-detect (begin()) once picked the 1.91" 536x240 panel at boot.
  if (!panel.beginAMOLED_241()) return false;
  gOrient = o; gMirror = mirror;
  applyRes();
  lv_init();
  const size_t px = (size_t)MAXPIX / 10;                         // 1/10 of the screen per buffer, two buffers
  buf1 = (lv_color_t*)heap_caps_malloc(px * sizeof(lv_color_t), MALLOC_CAP_SPIRAM);
  buf2 = (lv_color_t*)heap_caps_malloc(px * sizeof(lv_color_t), MALLOC_CAP_SPIRAM);
  shadow = (uint16_t*)heap_caps_calloc(MAXPIX, 2, MALLOC_CAP_SPIRAM);
  if (!buf1 || !buf2) return false;
  lv_disp_draw_buf_init(&drawBuf, buf1, buf2, px);
  lv_disp_drv_init(&dispDrv);
  dispDrv.hor_res = W;
  dispDrv.ver_res = H;
  dispDrv.flush_cb = flushCb;
  dispDrv.rounder_cb = rounderCb;
  dispDrv.draw_buf = &drawBuf;
  disp = lv_disp_drv_register(&dispDrv);

  lv_indev_drv_init(&indevDrv);
  indevDrv.type = LV_INDEV_TYPE_POINTER;
  indevDrv.read_cb = touchCb;
  indevDrv.long_press_time = 800;
  indevDrv.scroll_limit = 12;
  indevDrv.gesture_limit = 40;        // a drag this long is a swipe; buttons check it too (see ui tapOk)
  indevDrv.gesture_min_velocity = 2;
  lv_indev_drv_register(&indevDrv);
  Serial.printf("[t4s3] panel %dx%d orient=%d (lib rotation %d) mirror=%d, LVGL %d.%d.%d\n", W, H, (int)o,
                (int)libRotation(o), (int)mirror, LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH);
  return true;
}

void setOrientation(Orient o, bool mirror) {
  gOrient = o; gMirror = mirror;
  applyRes();
  if (disp) {
    dispDrv.hor_res = W;
    dispDrv.ver_res = H;
    lv_disp_drv_update(disp, &dispDrv);
  }
  Serial.printf("[t4s3] orientation %d (lib rotation %d) -> %dx%d mirror=%d\n", (int)o, (int)libRotation(o), W, H, (int)mirror);
}

int width() { return W; }
int height() { return H; }
bool portrait() { return H > W; }
void setBrightness(uint8_t level) { panel.setBrightness(level); }

// ---------------------------------------------------------------- screenshot
static uint32_t crc32(const uint8_t* d, size_t n) {              // same as zlib.crc32
  uint32_t c = 0xFFFFFFFFu;
  for (size_t i = 0; i < n; i++) {
    c ^= d[i];
    for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
  }
  return ~c;
}

// USB CDC on this board drops bytes when its buffer overflows (tx timeout is 0 so the display never stalls without a
// PC), so wait for room before every chunk.
static void pacedWrite(const char* s, size_t n) {
  uint32_t t0 = millis();
  while (n) {
    int room = Serial.availableForWrite();
    if (room < 64) { if (millis() - t0 > 1500) return; delay(2); continue; }
    size_t k = n < (size_t)(room - 16) ? n : (size_t)(room - 16);
    if (k > 256) k = 256;
    Serial.write((const uint8_t*)s, k);
    s += k; n -= k;
  }
}

bool shotFreeze() {
  if (!shadow) { Serial.println("@ERR no shadow buffer"); return false; }
  if (!frozen) frozen = (uint16_t*)heap_caps_malloc((size_t)MAXPIX * 2, MALLOC_CAP_SPIRAM);
  if (!frozen) { Serial.println("@ERR out of memory"); return false; }
  lv_refr_now(disp);                                             // make sure everything pending is drawn
  fW = W; fH = H;
  memcpy(frozen, shadow, (size_t)fW * fH * 2);
  Serial.printf("@SHOT %d %d rgb565\n", fW, fH);
  return true;
}

void shotRows(int y0, int y1) {
  if (!frozen || fW <= 0) { Serial.println("@ERR send !shot first"); return; }
  if (fW > 600) { Serial.println("@ERR row wider than the row buffer"); return; }   // line / raw below hold 600 px
  if (y0 < 0) y0 = 0;
  if (y1 >= fH) y1 = fH - 1;
  static char line[16 + 600 * 6 + 8];
  static uint8_t raw[600 * 2];
  for (int y = y0; y <= y1; y++) {
    const uint16_t* row = frozen + (size_t)y * fW;
    for (int x = 0; x < fW; x++) {
      uint16_t v = (uint16_t)((row[x] << 8) | (row[x] >> 8));   // LV_COLOR_16_SWAP: stored big-endian
      raw[2 * x] = (uint8_t)(v & 0xFF); raw[2 * x + 1] = (uint8_t)(v >> 8);
    }
    int k = snprintf(line, sizeof line, "#%d %08lx ", y, (unsigned long)crc32(raw, (size_t)fW * 2));
    int x = 0;
    while (x < fW) {
      uint16_t v = (uint16_t)(raw[2 * x] | (raw[2 * x + 1] << 8));
      int r = 1;
      while (x + r < fW && r < 255 && (uint16_t)(raw[2 * (x + r)] | (raw[2 * (x + r) + 1] << 8)) == v) r++;
      k += snprintf(line + k, sizeof line - k, "%02x%04x", r, v);
      x += r;
    }
    line[k++] = '\n';
    pacedWrite(line, (size_t)k);
  }
  pacedWrite("@END rows\n", 10);
}

}  // namespace t4
#endif
