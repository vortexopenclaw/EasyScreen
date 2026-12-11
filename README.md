# Jimmy's Simple Uniden Screen

A small touch-screen display for your Uniden radar detector. It connects to the detector over Bluetooth and shows alerts on a bigger screen.

Works with: Uniden R4, R4W, R8, R8W, R9 and R9W (R9/R9W not yet tested).

Boards: **CYD 2.8"** (ESP32-2432S028R), and the **LilyGO T4-S3** (experimental, not yet tested).

## Theme preview

![LilyGO T4-S3 screens: idle, laser, K band, Ka multi-alert, locked-out X band, speed camera](docs/images/vortex-theme/contact-sheet.png)

More screens (menu, portrait) in [docs/THEMES.md](docs/THEMES.md).

## How to install
1. Go to the **Releases** page (right side of this page) and download the newest **.html** file (the 1.1 Preview for the T4-S3 screen).
2. Plug your display into your computer with a USB cable.
3. Open the file you downloaded in **Chrome or Edge**.
4. Click **Connect**, pick the USB port, and choose your board.
5. Click **Flash to display**. Wait for it to finish.

That's it. The same page lets you change settings and read the log if something goes wrong.

Tip: the **Demo** build shows fake alerts, so you can try the screen without a detector.

## First time using it
1. Put your detector in Bluetooth pairing mode and power on the display.
2. The display finds the detector and pairs. Tap the screen to open the menu for brightness, colors, layout and more.
3. Using the R/Tach phone app too? Connect the phone to the **display** (the entry ending in "@Display"), never straight
   to the detector: the detector only accepts one Bluetooth connection at a time.

Step-by-step guide with what to buy and how it all connects: [docs/SETUP.md](docs/SETUP.md).

## Notes
* **Unofficial.** Not made or supported by Uniden.
* Use at your own risk. Radar detectors are restricted in some places. Don't let a screen distract you from driving.
* Car brand logos belong to their owners and are only for personal use. Delete `src/brands.h` to build without them.

## For developers
Build instructions, how it works and the Bluetooth details are in [docs/TECHNICAL.md](docs/TECHNICAL.md).

## License
GNU General Public License v3.0. See `LICENSE`.
