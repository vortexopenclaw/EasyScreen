// t4s3_lvgl.h - LilyGO T4-S3 (2.41" RM690B0 AMOLED 600x450, CST226SE touch) <-> LVGL 8.4 glue.
//
// The panel/touch/flush glue is adapted from kennygarreau/v1g2-t4s3 src/LV_Helper.cpp (MIT, Copyright (c) 2024 Kenny
// Garreau), which in turn is LilyGO's LV_Helper by Lewis He (MIT, Copyright (c) 2023 Shenzhen Xin Yuan Electronic
// Technology Co., Ltd). Changes here: runtime orientation (all four rotations), HUD mirror done in the flush callback,
// a shadow copy of the screen for the "!shot" USB screenshot command, and a touch log ("!touchlog 1").
#pragma once
#if defined(T4S3) && T4S3
#include <Arduino.h>
#include <lvgl.h>

namespace t4 {

// Orientation as offered in the menu. Values are what is stored in Preferences ("orient").
enum Orient : uint8_t { O_LAND = 0, O_LAND_FLIP = 1, O_PORT = 2, O_PORT_FLIP = 3, O_N = 4 };

bool begin(Orient o, bool mirror);           // panel + LVGL display and touch drivers
void setOrientation(Orient o, bool mirror);  // takes effect at once; LVGL's resolution follows (600x450 or 450x600)
int width();
int height();
bool portrait();
void setBrightness(uint8_t level);           // 0..255
uint8_t libRotation(Orient o);               // LilyGo_Class rotation number used for an orientation

extern volatile bool touchLog;               // "!touchlog 1": print touch points (raw and as LVGL sees them)

// Screenshot over USB serial ("!shot", then "!shotrows y0 y1"). Rows are RGB565, run-length coded, one per line:
//   #<row> <crc32 of the row's 16-bit pixels, little-endian> <runs: 2 hex count + 4 hex colour, repeated>
bool shotFreeze();                           // copy the current screen; prints "@SHOT <w> <h> rgb565"
void shotRows(int y0, int y1);               // prints the frozen rows y0..y1 (paced: USB CDC drops bytes on bursts)

}  // namespace t4
#endif
