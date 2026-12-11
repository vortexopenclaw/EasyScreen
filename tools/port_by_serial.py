# PlatformIO pre-script: optional port guard. If a USB serial number is configured, find the board's serial port by
# that number (so it works in any USB socket) and refuse to upload or monitor if it isn't plugged in, instead of
# letting PlatformIO guess a port. A guessed or wildcard port can reset a different ESP32 on the same computer into
# download mode.
#
# Configure it per machine (nothing is hardcoded here), in platformio_override.ini (see the .example file):
#   custom_usb_serial = <serial>            or the environment variable UNIDEN_USB_SERIAL
#   custom_protected_serials = <s1>,<s2>    or UNIDEN_PROTECTED_SERIALS: boards whose port must never be opened
# With neither set, PlatformIO's normal port detection is used.
Import("env")  # noqa: F821  (SCons)

import os
import sys
from serial.tools import list_ports


def _opt(name, var):
    v = env.GetProjectOption(name, "") or os.environ.get(var, "")  # noqa: F821
    return v.strip()


TARGET_SERIAL = _opt("custom_usb_serial", "UNIDEN_USB_SERIAL").upper()
PROTECTED = {s.strip().upper() for s in _opt("custom_protected_serials", "UNIDEN_PROTECTED_SERIALS").split(",")
             if s.strip()}

targets = set(COMMAND_LINE_TARGETS)  # noqa: F821
needs_port = bool(targets & {"upload", "uploadfs", "monitor", "erase", "upload_and_monitor"})

if TARGET_SERIAL:
    if TARGET_SERIAL in PROTECTED:
        print("port_by_serial: the configured board is also in the protected list; refusing.", file=sys.stderr)
        env.Exit(1)  # noqa: F821
    matches = [p.device for p in list_ports.comports()
               if (p.serial_number or "").upper() == TARGET_SERIAL
               and (p.device.startswith("/dev/cu.") or sys.platform != "darwin")]
    if len(matches) == 1:
        port = matches[0]
        env.Replace(UPLOAD_PORT=port, MONITOR_PORT=port)  # noqa: F821
        print(f"port_by_serial: configured board -> {port}")
    elif needs_port:
        print(f"port_by_serial: configured board not found ({len(matches)} matches); refusing to guess a port.",
              file=sys.stderr)
        env.Exit(1)  # noqa: F821
elif PROTECTED and needs_port and not env.GetProjectOption("upload_port", ""):  # noqa: F821
    print("port_by_serial: protected boards are configured but no custom_usb_serial or upload_port; "
          "refusing to let PlatformIO guess a port.", file=sys.stderr)
    env.Exit(1)  # noqa: F821
