# Jimmy's Simple Uniden Screen

A small touch-screen display for Uniden R4 / R4W / R8 / R8W / R9 / R9W radar detectors, over Bluetooth LE. It shows the detector's
alerts in a layout modelled on the detector's own screen, and can relay the detector to a phone app (for example HighwayRadar)
at the same time. Runs on the 2.8" "CYD" (ESP32-2432S028R) and, as an experimental port, the LilyGO T4-S3 AMOLED.
A browser-based tool (`tools/`, built into `R8-CYD-Tool.html`) flashes the firmware and changes every setting over USB.

> **Unofficial.** This project is not made, endorsed or supported by Uniden. "Uniden", "R8", "R9" and the other names are the
> property of their owners. The Bluetooth protocol was worked out by watching the detector's behaviour.
> **Use at your own risk.** Radar detectors are restricted or illegal in some places, and a display must never distract you from driving.
> The R9/R9W and T4-S3 support is untested on real hardware.

## License and credits
The project's own code is licensed under the **GNU General Public License v3.0** (see `LICENSE`). Copyright is held by the project author.
* `lib_t4s3/LilyGo-AMOLED` - LILYGO AMOLED driver, MIT License (see the LICENSE file in that folder).
* Uses [TFT_eSPI](https://github.com/Bodmer/TFT_eSPI) (Bodmer), [NimBLE-Arduino](https://github.com/h2zero/NimBLE-Arduino) (h2zero, Apache-2.0)
  and [SensorLib](https://github.com/lewisxhe/SensorLib) (lewisxhe, MIT), fetched by PlatformIO at build time under their own licenses.
* The car-brand logos in `src/brands.h` and the Dodge logos in `src/custom_logo*.h` are trademarks of their respective owners. They are
  included only so a driver can show their own car's badge, for personal, non-commercial use, and are **not** covered by the GPL.
  If you are a rights holder and want a logo removed, open an issue. Delete `src/brands.h` to build without them.
* The thumbs-up mascot in `tools/jimmy_logo.svg` is an original drawing.

# R8W display for the CYD (ESP32-2432S028R)

Shows a Uniden R8W's live data on the 2.8" CYD in a layout modelled on the detector's own screen:
speed box, direction arrow, band, frequency, 8-segment signal bar. Receive-only: it never writes to the detector.

## Quick start

1. Install [PlatformIO](https://platformio.org/) (VS Code extension or CLI).
2. **Demo first** (no detector needed; cycles through K, Ka, X, speed camera, laser, two simultaneous alerts):
   `pio run -e cyd_demo -t upload`
3. **Real thing:** `pio run -e cyd -t upload`, then `pio device monitor`.
   The serial log prints every BLE device it sees. Put the R8W in range and powered; when you spot it,
   optionally pin it in `platformio.ini` with `-DR8_ADDRESS=\"AA:BB:CC:DD:EE:FF\"`.
   (By default it matches any device whose name contains "R8" or "Uniden".)

## If the screen looks wrong

| Symptom | Fix (in `platformio.ini` build_flags) |
|---|---|
| Colours inverted (white<->black) | already set: `-DTFT_INVERSION_ON=1` (this board needs it) |
| Red and blue swapped | add `-DTFT_RGB_ORDER=TFT_RGB` (the library default is already BGR, so `TFT_BGR` changes nothing). Note: on an inverted panel, red looks cyan and can be mistaken for a red/blue swap, so fix inversion first. |
| Upside down | add `-DTFT_ROT=3` |
| White/blank screen | try `-DILI9341_DRIVER=1` instead of `-DILI9341_2_DRIVER=1` (or `ST7789_DRIVER` on some two-USB boards) |

## Screen states

- **Alert:** red speed-box border, arrow (front = up, rear = down, side = left/right), band, frequency (amber), signal bar lit up to strength 1-8. Muted alerts are dimmed and flagged in the status line.
- **Speed camera:** "SPEED CAM", distance in feet, posted limit.
- **Clear:** green "CLEAR" and battery voltage.
- **Searching / no data:** shown when the BLE link is down or telemetry stops. Alerts are cleared when the link drops.

## If it says "NO DATA" while linked

"Linked" means the Bluetooth connection is up; "NO DATA" means no telemetry packet has been parsed for 5 s.
The bottom of the screen then shows `linked - waiting for data   ok:N bad:M` (packets parsed / rejected) and the last raw
packet received. The serial log (`pio device monitor`) shows what happened during connect:
- `[ble] subscribe ...` results; if either fails, the firmware retries after requesting pairing (`secureConnection`).
- an initial read of both characteristics, and a polling fallback (once per second) if no notifications arrive within 4 s.
- `[tel] #n ...` for the first packets, then every 30th.
Keep the phone app (HighwayRadar / Uniden) closed during this test; the detector probably serves one connection at a time.
If `bad` climbs, send the raw packet text so the parser can be adjusted.

## Relay: use HighwayRadar (or another phone app) at the same time

The detector accepts only one Bluetooth connection, so the CYD holds it and also presents itself to the phone as a copy of
the detector (same name, same services and characteristics). It passes the detector's data through to the phone.
On the phone app, pick the CYD in its device list instead of the detector (in HighwayRadar: Uniden > Rescan for devices).
The status line shows `+PHONE` while a phone is connected.
- Writes from the phone (mute, lockouts, settings) are forwarded to the detector. Build with `-DRELAY_FORWARD_WRITES=0`
  for one-way data only, or `-DRELAY=0` to turn the relay off entirely.
- The CYD remembers the detector (address, name, device info) after the first successful link. At power-up it then starts
  advertising to the phone immediately and connects straight to the detector without scanning, so it normally wins the race
  against the phone. If the detector link drops, phones are disconnected (no stale alerts) and reconnect on their own.
- For the CYD to win reliably, the phone should not know the real detector: in HighwayRadar tap Forget device, and remove it
  from iOS Settings > Bluetooth if it is listed there. Then connect to the CYD's copy once.
- Unverified: whether a given phone app accepts the copy.
- **Pairing mode.** Phones must pair (bond) with the display, and can only do so while it is in pairing mode: 3 minutes
  at power-up when no phone is paired, 2 minutes from menu > Pair phone or USB `!pair [seconds]` (`!pair 0` ends it).
  Every relay characteristic and CCCD needs an encrypted link; Pairing Requests outside pairing mode are refused in
  `src/relay_gate.c`; only encrypted, bonded links get notifications, reads and writes, and other links are dropped.
  Up to 4 phone bonds; detector bonds are never evicted. `!forgetphones` (menu > Forget phones) removes phone bonds,
  `!bonds` lists bonds and links. R/Tach reconnects by itself only to devices the phone has bonded with, so bonding is
  also what makes the automatic reconnect work. Details: [SECURITY_REVIEW.md](SECURITY_REVIEW.md).

## LilyGO T4-S3 build (2.41" AMOLED)
Environments `t4s3` (real) and `t4s3_demo` (fake alerts). Same BLE / relay / parser core as the CYD; the T4-S3 has its own
native LVGL 8.4 UI drawn at the panel's resolution (600x450 landscape or 450x600 portrait), no scaling:

- `src/t4s3_lvgl.*`: panel, touch and flush glue, adapted from kennygarreau/v1g2-t4s3 `LV_Helper` (MIT). All four rotations
  (the LilyGO library's `setRotation` also turns the touch controller), HUD mirror done in the flush callback.
- `src/t4s3_ui.h`: separate LVGL screens (idle, alert, menu, orientation, colours, diagnostics). A screen switch builds the
  new screen and deletes the old one. Buttons act on a tap only: a press that moved more than 30 px (a swipe) is ignored.
- `src/uniden_settings.h`: the detector's own display settings from Settings1 (frame colour, arrow / band colours, idle
  display Scan / Mode / Time, Scan Icon heart, left box, mph / km/h, Laser Gun ID, mute-memory bands, GPS). The last read
  is kept in flash so the screen matches the detector from power-up. Colours can be set manually instead (menu > Colours).
- Alerts: band, frequency, arrow, 8-segment bar, up to 4 alerts as rows, held 1.5 s after they end. MUTE / UNMUTE and
  LOCK OUT / UNLOCK (LOCK OUT only where the detector can lock out: X/K, Ka and MRCD only with Mute Memory = X,K,Ka, needs
  GPS). The buttons only log the command unless built with `-DUI_DETECTOR_WRITES=1`. Locked-out alerts are grey.
- Fonts: Montserrat (LVGL built-ins plus Montserrat Bold 32 / 56 / 100 generated with lv_font_conv, OFL, `src/fonts/`).

USB commands added on the T4-S3: `!shot` + `!shotrows a b` (screenshot; `python tools/shot.py out.png [--ui menu]` makes a
PNG, re-requesting rows the USB serial dropped), `!touchlog 1` (prints every touch: raw and LVGL coordinates, TAP / swipe
ignored), `!ui main|menu|orient|colors|diag|forget`, `!set orient 0..3` (landscape, landscape flipped, portrait, portrait
flipped), `!set hud 0|1`, `!set colsrc 0|1`, `!set frame 0..7`, `!set bpct 5..100`, `!set shot 0|1` (screenshot mode, not saved:
the demo build shows the detector model and a connected phone instead of the DEMO text, and a steady 62 mph), and in the
demo build `!demo <s>` (hold the demo at second s; -1 runs it) and `!alert <raw packet>`. `!set layout N` keeps its CYD meaning (0 normal, 1 flip, 2 HUD, 3 HUD flip).
ESP32-S3 images are flashed at 0x0 like the CYD ones. Uploads use 115200 (faster speeds failed on this board's USB).

## PC tool (R8-CYD-Tool.html)
Open `R8-CYD-Tool.html` in Chrome or Edge (no install). Connect to the COM port, flash the real or demo firmware (both are embedded; the flashing library downloads on first use), change every setting, and read/save the diagnostics log. Rebuild it with `python3 tools/make_tool.py real.bin demo.bin R8-CYD-Tool.html`. USB commands: `!ver !get !list !set bright|info|layout|link N !set acol I V !reboot !clearlog`.

## Diagnostics
Menu > **Diagnostics** shows the last event-log lines and counters (detector connects/drops, phone connects/drops, free memory), and has a **Wi-Fi log page** switch. With it ON, join the Wi-Fi network `R8CYD-LOG` (password `r8cyd-diag`) on a phone or PC and open `http://192.168.4.1` for the full log, raw packets and a plain-text download (`/log.txt`). The page can also save your home Wi-Fi; the display then shows its home-network address too. The page switches itself off after 20 minutes.
The same log is on the USB serial port (115200 baud): send `l` for the full dump, `s` for a status line; a status line is printed every 30 s. The event log survives crashes and resets (not power loss) and records the reset reason at each boot.

## Mute button (removed)
The on-screen MUTE button was removed: it was linked to random HighwayRadar disconnects. The code is still behind `-DMUTE_BUTTON=1` but is off by default.

## Menu (touchscreen or the BOOT button)

| Action | Touch | BOOT button |
|---|---|---|
| Open the menu | tap anywhere on the main screen | hold ~0.7 s |
| Move to the next row | (tap a row directly) | short press |
| Change / select a row | tap the row | hold ~0.7 s |
| Close the menu | tap **EXIT MENU** | select **EXIT MENU** |

Rows: **Info Box** (opens a list: Speed, Voltage, Compass, and **Car brands**, a paged alphabetical picker of 72 logos: the 70 brands plus your Dodge and Dodge R/T images), **Brightness** (5 / 15 / 30 / 50 / 75 / 100 %), **Color Settings** (opens a page: tap a band to cycle its colour through
Red, Blue, Green, Orange, Yellow, White, Violet; the last row, Clear text, sets the colour of the idle "CLEAR" label or turns it Off; BACK returns), **Screen Layout** (opens a list: Normal, Flip = upside down, HUD = mirrored, HUD flip = mirrored and upside down), **Radar Link** on/off,
**Calibrate Touch**, **EXIT MENU**.
Default arrow colours: X red, K yellow, Ka blue, MRCD/MRCT red (RT3/RT4 follow them), Gatso/camera red (colours the
SPEED CAM label; camera warnings have no arrow), Laser red. POP bands follow their base band. Muted alerts are dimmed.
- The menu stays open until you choose EXIT MENU (no idle timeout).
- The real build also closes the menu if an alert or camera warning arrives, so it can't hide one.
  The demo build never auto-closes (its fake alerts never stop). Override with `-DMENU_CLOSE_ON_ALERT=0` or `1`.
- The menu is never mirrored; in the Flip layouts it is drawn upside down so it reads the right way up (touch is adjusted to match).
  HUD layouts apply to the main screen when you close the menu.
- Brightness and mirror are remembered across power cycles.
- **Radar link OFF** stops scanning and drops the Bluetooth connection, which frees the detector for another app
  (e.g. HighwayRadar on your phone). It is always ON again at power-up.
- Don't hold BOOT while pressing RESET or powering up: that puts the ESP32 in flashing mode.

### Touch calibration
If touches don't line up, open the menu (touch, or hold BOOT) and choose **Calibrate Touch** (use BOOT short press /
hold if touch is too far off to hit the row). Tap the four crosshairs in turn with a fingertip. This measures scale,
offset and any flipped or swapped axes for your panel and stores the result in flash (all builds share it). A dot then
follows your finger so you can check it; press BOOT to finish. BOOT cancels at any point and keeps the old settings.

`cyd_test` shows the same magenta dot and prints raw/mapped values on serial, using the stored calibration.
Before any calibration a default mapping is used; `-DTOUCH_FLIP_X`, `-DTOUCH_FLIP_Y`, `-DTOUCH_SWAP_XY` adjust that
default (see `src/touch.h`).

### Info box and idle scan bar
The left box can show speed (mph), battery voltage, a compass (needle plus the heading text) or a logo. With no alerts the
right panel shows an animated "SCANNING" bar instead of the voltage; voltage still appears in the status line.
**Dodge** and **R/T** show (without the outline box) two logo images supplied by the owner (converted with `tools/make_logo.py`, slots 1 and 2).
To change them: `pip install pillow`, then `python tools/make_logo.py my_image.png 1` (or `2`; optional `--crop x0,y0,x1,y1`),
rebuild and flash. White or transparent backgrounds become black.
The car-brand logos come from two collage images cut up by `tools/make_brands.py collage1.jpg collage2.jpg` (writes `src/brands.h`);
the sharper second collage is used except where its logos had visible errors. With no image in a slot, a generic car icon is shown.
Rename the labels in `IB_NAME` in `src/main.cpp`.

## HUD / mirror mode (windshield reflection)

Choose **Screen layout > HUD** in the menu to flip the picture left-to-right (HUD flip also turns it upside down; Flip only turns it upside down).
To start in mirror mode on a fresh board, add `-DHUD_MIRROR_DEFAULT=1`.
The flip is done by the display controller, so it costs no speed or memory.

Check it with `cyd_test`: it shows a "TOP-LEFT" label in the top-left corner and "RIGHT ->" in the bottom-right.
With mirror ON everything should be flipped left-to-right. If it comes out **upside down** instead, build with
`-DHUD_MIRROR_ROT=5` (or `7` if you also set `-DTFT_ROT=3`).

For a HUD, lay the board flat on the dash, screen up, and use a dark/low-reflection pad under it.

## Other Uniden models (R8, R4, R9)
The scan accepts names containing "R8" or "Uniden", or starting with "R4" / "R9". Other models are untested here. The parser is
tolerant of shorter packets and of alerts with no direction field (no arrow is drawn). If an alert can't be parsed it is shown as a
generic "ALERT" instead of being ignored. If a model doesn't connect or shows no data, the diagnostics page and the raw packet
text on screen show what it sends.

## Protocol notes

Parser follows <https://github.com/JeremyWhittaker/unidenr8_bluetooth/blob/main/docs/PROTOCOL.md>.
Test it on a PC: `g++ -std=c++11 -I src test/host_test.cpp -o r8test && ./r8test`.

Not verified on hardware (the source repo's author only has a non-W R8, and active alerts were captured by another project on an R8W):
- The speed value's unit (assumed mph). Compare against your speedometer.
- The side-arrow meaning for direction `S`, and how the detector's own display draws it.
- Whether the R8W accepts a second BLE connection while the Uniden phone app is connected. Likely one at a time.
- Whether the R8W requires pairing before it allows notifications.

## What we've learned on hardware (R8W, R4W)

Observed with this firmware on an R8W and an R4W, by watching the Bluetooth traffic and changing settings on the detector.
Items marked *(other docs)* come from the projects linked above and haven't been confirmed here yet.

**Connecting**
- A detector only pairs while it's in **BT pairing mode**. Otherwise pairing fails with SMP error 0x509 ("repeated
  attempts"). Once paired, it reconnects without pairing mode.
- A detector serves one phone-side connection at a time. Connect the phone to the display, never straight to the detector.
- The advertised name is `<model>@xx`, e.g. `R8W@xx` (two hex digits that differ per unit). The Device Information Model
  Number is a module ID; the model is the first field of the firmware revision (`R8W/...`).
- The R4W uses the same services and payloads as the R8W.

**Relaying to R/Tach**
- R/Tach only lists names whose part before `@` is a model it knows, so the display advertises `<model>@Display`.
- R/Tach subscribes to notifications faster than Android can queue them and some are dropped, so the display sends
  telemetry and alerts to a paired phone whether or not it subscribed.
- R/Tach crashed when relayed a settings notification shorter than the full table. The display never passes on a short
  settings value; it re-reads the full table instead.
- R/Tach only reconnects automatically to a device the phone has paired with, under the same name it used last.

**Settings**
- Writing a setting works: `BTreqSETC:<index>=<value>` on the command characteristic, answered with `RDrespACK`.
  Confirmed with byte 53 of Settings1, the display color (0 blue, 1 amber, 5 red).
- Settings offsets the display reads are listed in `src/uniden_settings.h`. Byte 53 is confirmed by changing the setting
  and comparing Settings1 before and after; the others are being confirmed the same way.
- Other replies seen: `RDrptDURL:<firmware url>` (answer to `BTreqGWURL:`), `RDrptWIAP:<Wi-Fi name>` (answer to
  `BTreqGWAP:`).

**Alerts and telemetry**
- A real laser alert (R8W laser test): `1,01,LASER,8,0,1,0,1&0&0&0`. The direction field is `0` (no arrow), the alert ID
  is `01`, and field 5 is the laser gun ID.
- The raw signal value goes well above 41: a strong Ka alert read 133 to 159 at 8 of 8 strength.
- Telemetry with no GPS fix: `11.9&0&0,0,0,D&0&4&C&N`. GPS status `D` means no fix, so the display shows `---` instead of 0.
- Mute field: 1 not muted, 2 muted, 3 mute memory (locked out), 4 auto mute memory. 5 and 6 *(other docs)*.
- Lock out and unlock *(other docs, not yet sent to a detector by us)*: `BTreqMMEM:1,<f>` / `BTreqMMEM:0,<f>`, where
  `<f>` is the frequency without the dot and last digit (24.1500 -> 24150), plus 5000 for MRCD. Lockouts are stored in
  the detector, so the display, the detector and R/Tach always agree.

This is a convenience display; the detector itself is the safety device.
