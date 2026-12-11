# Security and privacy review (December 2026)

Pre-publication review of the T4-S3 / native-UI work on top of the upstream CYD firmware.

## Scope

- Every file changed relative to upstream `main`: firmware (`src/`), build configuration (`platformio.ini`), helper
  scripts (`tools/`) and documentation (`docs/`).
- Attack surface of the running firmware: the BLE relay that phones connect to, the BLE client link to the detector,
  the USB serial command interface, the optional Wi-Fi diagnostics access point, and stored settings (NVS).
- Publication hygiene: identifying data (device addresses, USB serial numbers, names, local paths, network names,
  location data), credentials, captured logs, and third-party material, in the working tree and in commit history.

Not in scope: the PC flashing tool in `dist/` and other files unchanged from upstream (except where the firmware's
attack surface depends on them, such as `src/diag.h`), the detector's own firmware, and the phone app.

## Method

- Secret scanners over the tree and over every commit in the range: gitleaks and trufflehog. Both found nothing
  in the changed files. trufflehog's hits on the bundled upstream HTML tool were base64 data, not credentials.
- Pattern searches over diffs, commit messages and author fields: MAC / BLE / USB-serial formats, IP addresses, email
  addresses, home-directory paths, Wi-Fi names, coordinates and API-key formats.
- Manual review of the BLE relay, USB commands, Wi-Fi page, parsers, string and buffer handling, format strings and
  NVS reads and writes.
- Rule-based review of the changed source files using Alibaba open-code-review in delegation mode
  (`ocr delegate preview` / `ocr delegate rule`). No model provider was configured.
- All four PlatformIO environments built, plus the host-side parser tests (`test/host_test.cpp`).

## Findings fixed

### Privacy

| # | Finding | Fix |
|---|---------|-----|
| P1 | USB serial numbers of specific development boards were hardcoded in `platformio.ini`, `tools/port_by_serial.py` and `tools/shot.py`. | Moved to an untracked `platformio_override.ini` (template: `platformio_override.ini.example`) or the environment variables `UNIDEN_USB_SERIAL` / `UNIDEN_PROTECTED_SERIALS`. With nothing configured, PlatformIO's normal port detection is used. |
| P2 | A specific detector's Bluetooth address and per-unit name suffix appeared in comments and docs. | Replaced with placeholders (`aa:bb:cc:dd:ee:ff`, `R8W@xx`). A pinned address is now a local build flag only (see the override example). |
| P3 | Personal names in comments and docs. | Removed. |
| P4 | Captured data from a specific detector, and a verbatim copy of a third-party app's data file, were committed under `tools/captures/`. | Removed from the repository. `tools/captures/`, `captures/`, `*.log` and packet captures are git-ignored. Protocol details are documented from our own captures in `docs/TECHNICAL.md`. |
| P5 | Comments named internal identifiers of the third-party phone app. | Reworded as observed behaviour. |

The commits proposed for publication are re-created on top of upstream, so no earlier commit contains the removed data.

### Firmware

| # | Finding | Fix |
|---|---------|-----|
| S1 | `lockoutCode()` converted an unbounded digit string from a BLE alert packet into a `long`. MRCD alerts could overflow it (undefined behaviour). | Strings over 9 digits are rejected. Covered by a host test. |
| S2 | A detector command queued from the UI or USB could overwrite the shared command buffer while the BLE task was still sending the previous one. | The BLE task copies the command before clearing the request flag. |
| S3 | `!det <addr>` stored any 17-character string as the detector address. | Requires the `xx:xx:xx:xx:xx:xx` hex format. |
| S4 | The screenshot row encoder's buffers assume a width of 600 px or less. A larger panel width would overflow them. | Explicit guard. |
| S5 | Host tests were stale: one expected the old direction handling, and one exercised a header that has been removed. | Updated, and tests added for the settings parser's bounds and the lock-out code. |
| S6 | `tools/shot.py` crashed on a garbled `@SHOT` line. `tools/merge_settings_dump.py` had a redundant condition and left files open. | Fixed. |

Checked with no issue found:
- Alert, telemetry and settings parsing uses `std::string` with explicit bounds and range checks. Settings bytes are
  read only within the received length.
- Phone writes are clamped to the queue buffer (244 bytes).
- Short settings notifications are held back.
- NVS blobs are read into fixed buffers with size limits and validated before use.
- All `printf`-style calls use constant format strings, and every `vsnprintf` is bounded.

## Open recommendations

These are design-level changes. They need testing on hardware with the phone app, so they haven't been made here.

1. **BLE relay accepts any phone (high): RESOLVED.** See "Phone pairing (relay access control)" below.
2. **Wi-Fi diagnostics access point (medium).** It's off by default, started from the menu, not remembered across
   reboots, and switches itself off after 20 minutes. While it's on:
   - The WPA2 password is a fixed value published in the source and shown on screen, so the network is effectively
     open.
   - The page shows the event log and recent packets, which include the detector's Bluetooth address.
   - An unauthenticated form sets the home Wi-Fi credentials.
   - After joining a home network, the same page is also served there and announced over mDNS.

   Recommended:
   - Use a random per-device password shown only on the display.
   - Serve only on the access-point interface.
   - Require on-device confirmation before saving network credentials.
3. **Credentials at rest (medium).** The home Wi-Fi password is stored in plain NVS, and flash encryption isn't enabled.
   Anyone with the device can read it. Consider NVS encryption, or document this limitation.
4. **USB command interface (low).** `!cmd` (raw detector command), `!det`, `!set` and the log dump have no
   authentication. This is acceptable for a port that needs physical access, but it should be documented.
5. **Identity exposure (low).** The relay copies the detector's manufacturer data and Device Information (model and
   firmware revision) to any device that connects. Its name also reveals the detector model.
6. **Logs (low).** The serial scan output lists nearby devices' Bluetooth addresses. The event log keeps the saved
   detector address. Consider shortening addresses in logs that leave the device.
7. **Shared state between tasks (low).** A few values are shared between the BLE host task, the BLE task and the UI
   loop without a lock. Nothing incorrect was observed, but it's fragile: the response text, detector name and model
   text.
8. **Planned OTA updates.** Before shipping them:
   - Accept signed images only.
   - Use HTTPS with certificate checking.
   - Document what an update check reveals, such as the device's IP address to the release host.

## Phone pairing (relay access control)

The relay used to accept any nearby device: it read and forwarded everything without encryption. It now works like the
detector's own BT Pairing mode.

- **Encrypted, bonded links only.** Every relay characteristic needs an encrypted link to read or write (`READ_ENC` /
  `WRITE_ENC`), and so do their notification descriptors (CCCDs). NimBLE registers CCCDs as open, so
  `src/relay_gate.c` sets the same flags on them after the server starts.
- **New bonds only in pairing mode.** For each phone connection, the Security Manager channel is wrapped
  (`relay_gate.c`). A Pairing Request that arrives outside pairing mode is answered with "Pairing Not Supported", so no
  keys are exchanged. Pairing mode opens for 3 minutes at power-up when no phone is paired, for 2 minutes from the menu
  (**Pair phone**) or USB `!pair`, and closes when a phone pairs or the time runs out. Pairing is Just Works with
  bonding (no passkey), the same as the detector. The display has no keypad, and the phone apps expect detector-style
  pairing. Anyone in radio range during the 2-minute window can pair, so pairing mode is short and has to be started
  on the display.
- **Only authorized links get data.** A link is authorized once it's encrypted with a bond that already existed, or
  with one made during pairing mode. Telemetry and alerts are only notified to authorized links. Reads return data only
  to authorized links, and writes from any other link are dropped before they reach the detector. A link that doesn't
  become authorized within 10 s (outside pairing mode) is disconnected. So is a link that tries to pair while pairing
  mode is off, and any bond made outside pairing mode is deleted at once (a second check behind the gate).
- **Bond store.** Bonds live in NimBLE's NVS store (8 entries). At most 4 phone bonds are kept; a fifth phone removes the
  oldest. The display's own bond with each detector it has linked to is recorded (`r8relay`/`dets`) and never evicted:
  NimBLE's default "store full" handler deletes the oldest bond of any kind, and is replaced. **Forget phones** (menu,
  with a confirm page) and USB `!forgetphones` delete every phone bond and keep the detector's. `!bonds` lists them.
- **Still advertising.** The display keeps advertising outside pairing mode, so paired phones can find it and reconnect
  automatically. The advertisement (name, the detector's manufacturer data) and the Device Information service stay
  readable without pairing; see item 5.
- **Verified on hardware** (R8W + Android phone with R/Tach 1.0.14, a Mac running bleak): a fresh phone pairs only while
  pairing mode is on and then gets live data. A paired phone reconnects by itself after the display restarts. An unpaired
  phone is rejected ("Pairing rejected" in R/Tach). An unpaired Mac gets "Insufficient Authentication/Encryption" on
  every relay read and subscription, and is disconnected about 2 s later without receiving any data. The detector link
  stays up throughout. iPhone isn't tested yet.


## Second review (independent model review, read-only)

Verdict: fine as a draft for testers, not yet for a release.

Fixed after the review:
- A phone link that presents a detector's address is never authorized.
- Detector writes queued from a phone or the screen are dropped when the detector link goes down, so nothing stale
  (for example a lockout) is sent later from a different place.
- The pairing-refusal reply is sent under the BLE host lock.

Open before a release:
- Keep an explicit list of phones paired in pairing mode and authorize only those.
- Never silently re-pair with a saved detector that has lost its key; ask on screen.
- Open the boot pairing window only once (or ask on screen to accept a new phone), and reject legacy pairing and short
  keys for phones.
- Shared strings between the BLE task and the UI (event log, saved detector) need a lock.
- CYD: add Pair phone / Forget phones to its menu, or document the USB commands.
- Wi-Fi diagnostics page: random per-device password, bounded and confirmed Wi-Fi credential saving, serve on the
  access point only.
- Pin the NimBLE-Arduino version (the pairing gate uses its internals), fail closed if the gate can't be installed, and
  build release images in CI from this branch.
