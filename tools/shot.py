#!/usr/bin/env python3
"""Screenshot of the T4-S3 display over USB serial, saved as PNG (no Pillow needed).

    python tools/shot.py out.png [--serial <usb-serial>] [--ui menu] [--wait 1.5]

The board is found by its USB serial number only (never a guessed or wildcard port: another ESP32 on the same computer
resets if its port is opened). --serial defaults to the UNIDEN_USB_SERIAL environment variable (`pio device list`
shows the SER= value); serials listed in UNIDEN_PROTECTED_SERIALS (comma-separated) are never opened. Sends "!shot" (the firmware freezes a copy of the screen and answers
"@SHOT <w> <h> rgb565"), then asks for rows in batches with "!shotrows <y0> <y1>". Each row line is
"#<y> <crc32> <runs>" where runs are 2 hex digits count + 4 hex digits RGB565. USB CDC on this board drops bytes on
long bursts, so every row is checked (length and CRC) and missing or corrupted rows are asked for again.
Needs pyserial (PlatformIO's Python has it).
"""
import argparse
import os
import struct
import sys
import time
import zlib

import serial
from serial.tools import list_ports

DEFAULT_SERIAL = os.environ.get("UNIDEN_USB_SERIAL", "")
PROTECTED = {s.strip().upper() for s in os.environ.get("UNIDEN_PROTECTED_SERIALS", "").split(",") if s.strip()}


def find_port(sn):
    if not sn:
        sys.exit("no board serial: pass --serial or set UNIDEN_USB_SERIAL")
    if sn.upper() in PROTECTED:
        sys.exit("that serial is in UNIDEN_PROTECTED_SERIALS; refusing to open it")
    for p in list_ports.comports():
        if (p.serial_number or "").upper() == sn.upper() and p.device.startswith("/dev/cu."):
            return p.device
    for p in list_ports.comports():           # non-macOS
        if (p.serial_number or "").upper() == sn.upper():
            return p.device
    sys.exit(f"board with USB serial {sn} not found")


def read_lines(s, until, timeout):
    """Collect lines until a line starts with `until` or the timeout passes."""
    out, buf, end = [], b"", time.time() + timeout
    while time.time() < end:
        d = s.read(8192)
        if d:
            buf += d
            while b"\n" in buf:
                ln, buf = buf.split(b"\n", 1)
                t = ln.decode("ascii", "replace").strip("\r")
                out.append(t)
                if t.startswith(until):
                    return out
    if buf:
        out.append(buf.decode("ascii", "replace"))
    return out


def decode_row(line, w):
    parts = line.split(" ")
    if len(parts) != 3 or not parts[0].startswith("#"):
        return None, None
    try:
        y = int(parts[0][1:])
        crc = int(parts[1], 16)
        runs = parts[2]
        if len(runs) % 6:
            return y, None
        px = []
        for i in range(0, len(runs), 6):
            n = int(runs[i:i + 2], 16)
            v = int(runs[i + 2:i + 6], 16)
            if n == 0:
                return y, None
            px.extend([v] * n)
        if len(px) != w:
            return y, None
        raw = b"".join(struct.pack("<H", v) for v in px)
        if zlib.crc32(raw) & 0xFFFFFFFF != crc:
            return y, None
        return y, px
    except ValueError:
        return None, None


def write_png(path, w, h, rows):
    out = bytearray()
    for y in range(h):
        out.append(0)
        for v in rows[y]:
            r = (v >> 11) & 31
            g = (v >> 5) & 63
            b = v & 31
            out += bytes(((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)))

    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(out), 9)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--serial", default=DEFAULT_SERIAL)
    ap.add_argument("--ui", help="switch the screen first: main, menu, orient, colors, diag")
    ap.add_argument("--wait", type=float, default=1.5, help="seconds to wait after --ui before the capture")
    ap.add_argument("--batch", type=int, default=8)
    a = ap.parse_args()

    s = serial.Serial(find_port(a.serial), 115200, timeout=0.05)
    time.sleep(0.3)
    s.reset_input_buffer()
    if a.ui:
        s.write(f"!ui {a.ui}\n".encode())
        time.sleep(a.wait)
    w = h = None
    for _ in range(5):
        s.reset_input_buffer()
        s.write(b"!shot\n")
        for ln in read_lines(s, "@SHOT", 3):
            if ln.startswith("@SHOT"):
                try:
                    _, w, h, _fmt = ln.split()
                    w, h = int(w), int(h)
                except ValueError:          # garbled line (USB CDC drops bytes): ask again
                    w = h = None
        if w:
            break
    if not w:
        sys.exit("no @SHOT answer")
    print(f"screen {w}x{h}")
    rows = [None] * h
    for attempt in range(12):
        missing = [y for y in range(h) if rows[y] is None]
        if not missing:
            break
        # group missing rows into ranges of up to `batch`
        i = 0
        bad = 0
        while i < len(missing):
            y0 = missing[i]
            y1 = y0
            while i + 1 < len(missing) and missing[i + 1] == y1 + 1 and y1 - y0 + 1 < a.batch:
                i += 1
                y1 = missing[i]
            i += 1
            s.write(f"!shotrows {y0} {y1}\n".encode())
            for ln in read_lines(s, "@END", 4):
                y, px = decode_row(ln, w)
                if y is not None and 0 <= y < h:
                    if px is None:
                        bad += 1
                    elif rows[y] is None:
                        rows[y] = px
        left = sum(r is None for r in rows)
        print(f"pass {attempt + 1}: {h - left}/{h} rows ok ({bad} corrupted, re-requesting {left})")
    s.close()
    if any(r is None for r in rows):
        sys.exit("gave up: rows still missing")
    write_png(a.out, w, h, rows)
    print("saved", a.out)


if __name__ == "__main__":
    main()
