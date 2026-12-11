# Theme preview

Screenshots of the LilyGO T4-S3 build (600 x 450 AMOLED, native LVGL UI), taken from the display itself over USB with
`tools/shot.py`. Colors follow the detector's own settings ("Match detector"); here the detector's frame color is Red.

![Six screens in landscape](images/vortex-theme/contact-sheet.png)

## Landscape

| | |
|---|---|
| ![Idle: speed, heading and sensitivity mode](images/vortex-theme/idle-landscape.png) | ![Laser alert with the gun named (DragonEye Compact)](images/vortex-theme/laser-dragoneye-compact-landscape.png) |
| Idle: speed and heading from the detector's GPS, sensitivity mode ("Auto"). | Laser, with the gun named (the detector's Laser Gun ID setting is on). |
| ![K band alert with LOCK OUT](images/vortex-theme/k-band-lock-out-landscape.png) | ![Ka alert with three alerts listed](images/vortex-theme/ka-multi-alert-landscape.png) |
| K band ahead. LOCK OUT shows only where the detector can lock out. | Several alerts at once: the main alert on top, the other alerts listed below it (never repeated). |
| ![X band alert in mute memory, grey, with UNLOCK](images/vortex-theme/x-band-locked-out-landscape.png) | ![Speed camera ahead](images/vortex-theme/speed-camera-landscape.png) |
| A locked-out (mute memory) alert is grey and offers UNLOCK. | Speed camera: distance and the posted limit. |
| ![Menu](images/vortex-theme/menu-landscape.png) | |
| Menu: brightness, orientation, colors, radar link, phone pairing, diagnostics, detector. | |

## Portrait

| | |
|---|---|
| ![Idle in portrait](images/vortex-theme/idle-portrait.png) | ![Laser alert in portrait](images/vortex-theme/laser-dragoneye-compact-portrait.png) |

## How these were made

The demo build (`pio run -e t4s3_demo -t upload`) has a screenshot mode, `!set shot 1` over USB (not saved). In this mode
the screen looks like real use: the detector model and a connected phone in the status bar instead of the demo text, and
a steady speed. Each alert is a real packet run through the same parser, for example
`!alert 1,01,LASER,8,0,15,0,1&0&0&0` for the laser shot (field 5 is the gun ID). See [TECHNICAL.md](TECHNICAL.md) for
the other USB commands.
