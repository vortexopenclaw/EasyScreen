# LilyGO T4-S3 port: facts gathered and plan

Source: LilyGO wiki (wiki.lilygo.cc/products/t4-series/t4-s3/quick-start.html) and the LilyGo-AMOLED-Series repo.

## Hardware
- ESP32-S3R8, 16 MB flash, 8 MB OPI PSRAM, native USB (CDC), BOOT = GPIO0
- Display: 2.41" AMOLED, RM690B0, QSPI, 450x600 (portrait natively)
  - DATA0/1/2/3 = GPIO 14/10/16/12, SCK 15, CS 11, RESET 13, TE 18 (reserved)
- Touch: CST226SE (I2C, SDA 6 / SCL 7, IRQ 8, RST 17), shared bus with PMU
- PMU: SY6970 (I2C 6/7, IRQ 5, EN 9). Power enable pin must be driven before the display works
- microSD (SPI): MISO 4, MOSI 2, SCK 3, CS 1

## Build facts (from LilyGO)
- Board "ESP32S3 Dev Module", QIO 80 MHz, 16 MB, partition 16M (3 MB app), OPI PSRAM, USB CDC on boot
- LilyGO's tested core is arduino-esp32 3.x (pioarduino); they state 2.x is unsupported
- Libraries they use: LilyGo-AMOLED-Series (LilyGo_Class), Arduino_GFX 1.6.9 / TFT_eSPI 2.5.43 / LVGL 9.x, SensorLib 0.5.1 (touch), XPowersLib (PMU)

## What is NOT available in the current build sandbox
- No ESP32-S3 toolchain (only xtensa-esp32), no pioarduino/arduino-esp32 3.x, none of the libraries above
- Package installs are blocked, so a T4-S3 firmware cannot be compiled or checked here yet

## Plan once packages can be installed
1. Add env `t4s3` (pioarduino platform, esp32-s3 board, 16 MB partitions, OPI PSRAM, USB CDC)
2. Split main.cpp into: core (BLE, relay, parsing, settings, diagnostics: unchanged) + a small display/touch layer
3. T4-S3 layer: LilyGo_Class begin(), 450x600 canvas in PSRAM, rotate to landscape 600x450 (or 450x600), touch via SensorLib (no calibration needed; drop the 4-corner routine)
4. Scale the UI from the fixed 320x240 coordinates to the new size
5. Tool: detect the chip (ESP32 vs ESP32-S3) and offer the matching merged image (S3 images also flash at 0x0)

## Status (after packages became available)
- ESP32-S3 toolchain installed; LilyGo AMOLED library vendored (lib_t4s3); builds `t4s3` and `t4s3_demo` compile on arduino-esp32 2.0.17
- Display layer, touch layer, brightness, flips implemented; scaler unit-tested on the PC; tool flashes both boards
- Untested on hardware: panel start-up on core 2.0.17 (LilyGO test with 3.x), colours, touch orientation, speed of the scaled refresh

## Status (native LVGL UI, December 2026)
- Runs on the real board: boots, links to the R8W within ~5 s, relay advertises `R8W@Display`, R/Tach connects through it.
- UI is native LVGL 8.4 at 600x450 / 450x600 (see docs/TECHNICAL.md). Screenshots via `tools/shot.py`.
- Panel rotations: library rotation 0 / 2 are landscape, 1 / 3 portrait. Which physical way up each one is has to be
  confirmed on the board.
- Touch has only been exercised by the owner; `!touchlog 1` logs every point for checking the mapping.
