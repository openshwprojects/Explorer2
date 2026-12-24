#!/usr/bin/env python3
"""Generates the firmware samples in testdata/archives.

What a maker's own tool writes is written by that tool where the tool can be had; the functions say which one. Those
samples are only made again when it is found. All contents are made up for the tests.

Usage:  python tools/generate_samples_firmware.py [output folder]
"""

import struct
import sys
import zlib
from pathlib import Path


def filler(n, seed):
    """Bytes that do not repeat, the same on every run"""
    out = bytearray()
    x = seed
    while len(out) < n:
        x = (x * 1103515245 + 12345) & 0x7FFFFFFF
        out += struct.pack("<I", x)[:3]
    return bytes(out[:n])


# ---------------------------------------------------------------------------------------------
# Zigbee OTA upgrade file with a Silicon Labs GBL image, and Sonoff's container around two updates
# ---------------------------------------------------------------------------------------------

def gbl_image():
    def tag(ident, data):
        return struct.pack("<II", ident, len(data)) + data

    return (tag(0x03A617EB, struct.pack("<II", 0x03000000, 0x100)) +
            tag(0xF40A0AF4, struct.pack("<III", 1, 0x01020304, 0) + bytes(range(16))) +
            tag(0xFE0101FE, struct.pack("<I", 0x4000) + filler(600, 7)) +
            tag(0xFD0303FD, struct.pack("<I", 0x6000) + filler(300, 8)) +
            tag(0xF70A0AF7, filler(64, 9)) +
            tag(0xFC0404FC, struct.pack("<I", 0x12345678)))


def zigbee_ota(name, image_type, version, elements, hardware=None):
    control = 4 if hardware else 0
    extra = struct.pack("<HH", *hardware) if hardware else b""
    body = b"".join(struct.pack("<HI", tag, len(data)) + data for tag, data in elements)
    head_len = 56 + len(extra)
    head = struct.pack("<IHHHHHIH", 0x0BEEF11E, 0x0100, head_len, control, 0x117C, image_type, version, 2)
    head += name.encode().ljust(32, b"\0") + struct.pack("<I", head_len + len(body)) + extra
    return head + body


def ewelink(version, images):
    at = 24 + 76 * len(images)
    head = bytes([3, len(images)]) + version.encode().ljust(18, b"\0")
    table = b""
    body = b""
    for name, data in images:
        while (at + len(body)) % 4:
            body += b"\0"
        table += (name.encode().ljust(32, b"\0") + version.encode().ljust(16, b"\0") +
                  struct.pack(">III", at + len(body), len(data), zlib.crc32(data)) + bytes(16))
        body += data
    return head + struct.pack(">I", zlib.crc32(head)) + table + body


def zigbee(out):
    update = zigbee_ota("Lamp firmware", 0x2101, 0x01020304, [(0, gbl_image()), (4, b"picture"), (0xF000, b"maker data")], (1, 3))
    (out / "zigbee_lamp.ota").write_bytes(update)
    (out / "zigbee_sonoff_two_images.bin").write_bytes(ewelink("1.2.0", [("END_DEVICE", update), ("METER-MCU", filler(700, 3))]))


def main():
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent / "testdata" / "archives"
    out.mkdir(parents=True, exist_ok=True)
    for make in (zigbee,):
        note = make(out)
        print(f"{make.__name__}: {note or 'written'}")


if __name__ == "__main__":
    main()
