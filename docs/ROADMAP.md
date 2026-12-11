# Roadmap (December 2026)

## v1.0 (in progress)
- T4-S3 native UI, landscape default, all orientations + HUD mirror, matches detector settings.
- Relay as `<model>@Display` (R/Tach requires the model before `@`).
- Colors: in Match-detector mode the Display tile changes the detector's own Background Color (BTreqSETC:53).
- Mute / lockout on alerts (commands known; enable after a live test). Tap anywhere on an alert = mute.

## Next
- OTA updates over Wi-Fi from GitHub Releases: display joins a hotspot / home Wi-Fi, checks the latest release for its
  board, shows an update icon. Keep display updates clearly separate from detector firmware updates
  (detector: BTreqGURL -> RDrptDURL url, compare with its software revision; show a distinct icon).
- Web installer on GitHub: pick hardware (T4-S3 / CYD), theme (Vortex native / Jimmy classic), flash from the browser.
- Detector picker on the display (and later from a phone): scan for detectors in pairing mode, choose one; relay name
  follows the linked model (R4W@Display, R8W@Display, R9W@Display, R9@Display).
- R9 / R9W: support the directional bars feature (Settings1 198-201: Direction Bar Mode, Front/Side/Rear Bar Color)
  and mirror it on the display when enabled on the detector. Support the original R9, not only the R9W.
- Diagnostics export for bug reports (Wi-Fi log page exists; consider QR code or relay to phone).
- Laser jammer integration: a single tap during laser disarms connected jammers.
- Other detectors: V1 Gen2, V1 Gen1 + V1C LE, Radenso DS1, Escort Redline 360c / MaxCam 360c / Max 4, Cobra RAD 700i.
- Optional auto-rotate (no IMU on the T4-S3; would need an add-on accelerometer).
- Stealth / dark mode: option to turn the detector's own screen off (Settings1 102 "Dim" = Off, BTreqSETC:102=0)
  while the custom display is on; display idles dark with only a small link/BT indicator lit and lights up only for
  alerts, optionally only unmuted / not-locked-out alerts.
- Keep installing and updating simple for non-technical users: plain-language steps (where to buy the display, how
  to connect detector -> display -> phone, never phone -> detector), one-click updates, clear error messages.
  Starting point: docs/SETUP.md.
- Release gates: Alibaba open-code-review pass, then a security/privacy review (no credentials, emails or identifying
  data in firmware, logs or OTA requests; signed/verified OTA images; HTTPS to GitHub; privacy note about what an
  update check reveals, e.g. IP address to GitHub).
- Live tests still owed: MUTE / LOCK OUT / UNLOCK against a real alert, GPS features in the car, laser jammers.
- Release build: hide debug status text on screen (e.g. "not sent", command echoes); keep it in tester builds and the log.
