#!/usr/bin/env python3
"""Generates the comic book samples:

    testdata/archives/  .cbz  .cbt  .cb7  .cbr

A comic book is an archive of page pictures: ZIP (.cbz), TAR (.cbt), 7z (.cb7), RAR (.cbr). Everything is written
here with the standard library, from the published descriptions of the formats: the pages (PNG, and baseline JPEG
whose blocks are flat), the ZIP and TAR archives, a 7z archive with one solid LZMA2 folder, and RAR 4 and RAR 5
archives whose files are stored without compression.

The pages show their number, so that a wrong page order is seen at once, and the archives hold them in an order no
reader wants (page10 before page2).

Usage:
    python tools/generate_samples_comics.py
    python tools/generate_samples_comics.py <repo_root>
"""

import io
import lzma
import struct
import sys
import tarfile
import zipfile
import zlib
from pathlib import Path


# ------------------------------------------------------------------------------ pages
SEGMENTS = {  # seven-segment digits: a b c d e f g
    "0": "abcdef", "1": "bc", "2": "abged", "3": "abgcd", "4": "fgbc", "5": "afgcd", "6": "afgecd", "7": "abc",
    "8": "abcdefg", "9": "abcdfg",
}


def page_pixels(number, w=120, h=180):
    """A page: a tinted sheet with its number in seven-segment digits. Rows of (r, g, b)."""
    tint = ((number * 53) % 96 + 150, (number * 97) % 96 + 150, (number * 31) % 96 + 150)
    rows = [[tint] * w for _ in range(h)]

    def box(x0, y0, x1, y1):
        for y in range(max(0, y0), min(h, y1)):
            for x in range(max(0, x0), min(w, x1)):
                rows[y][x] = (20, 20, 40)

    text = str(number)
    dw, dh, t = 28, 56, 6
    left = (w - len(text) * (dw + 8)) // 2
    top = (h - dh) // 2
    for i, ch in enumerate(text):
        x, y = left + i * (dw + 8), top
        for s in SEGMENTS[ch]:
            if s == "a": box(x, y, x + dw, y + t)
            if s == "g": box(x, y + dh // 2 - t // 2, x + dw, y + dh // 2 + t // 2)
            if s == "d": box(x, y + dh - t, x + dw, y + dh)
            if s == "f": box(x, y, x + t, y + dh // 2)
            if s == "b": box(x + dw - t, y, x + dw, y + dh // 2)
            if s == "e": box(x, y + dh // 2, x + t, y + dh)
            if s == "c": box(x + dw - t, y + dh // 2, x + dw, y + dh)
    return rows


def png(number, w=120, h=180) -> bytes:
    rows = page_pixels(number, w, h)
    raw = b"".join(b"\0" + bytes(c for px in row for c in px) for row in rows)

    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def jpeg(number, w=120, h=184) -> bytes:
    """Baseline greyscale JPEG whose 8x8 blocks are flat (DC coefficients only), so that no DCT is needed here"""
    rows = page_pixels(number, w, h)
    dc_len = [2, 3, 3, 3, 3, 3, 4, 5, 6, 7, 8, 9]
    dc_code = [0b00, 0b010, 0b011, 0b100, 0b101, 0b110, 0b1110, 0b11110, 0b111110, 0b1111110, 0b11111110, 0b111111110]
    bits, nbits, out = 0, 0, bytearray()

    def put(value, length):
        nonlocal bits, nbits
        bits = (bits << length) | value
        nbits += length
        while nbits >= 8:
            byte = (bits >> (nbits - 8)) & 0xFF
            out.append(byte)
            if byte == 0xFF:
                out.append(0)
            nbits -= 8

    last = 0
    for by in range(0, h, 8):
        for bx in range(0, w, 8):
            # the darkest pixel of the block, so that the thin strokes of the digits survive
            q = min((r * 299 + g * 587 + b * 114) // 1000 for y in range(by, by + 8) for (r, g, b) in rows[y][bx:bx + 8]) - 128
            diff, last = q - last, q
            size = abs(diff).bit_length()
            put(dc_code[size], dc_len[size])
            if size:
                put(diff if diff > 0 else diff + (1 << size) - 1, size)
            put(0b0, 1)                                 # end of block (own AC table: 0x00 -> "0", 0xF0 -> "10")
    if nbits:
        put((1 << (8 - nbits)) - 1, 8 - nbits)

    def seg(marker, body):
        return b"\xFF" + bytes([marker]) + struct.pack(">H", len(body) + 2) + body

    return (b"\xFF\xD8" + seg(0xE0, b"JFIF\0\x01\x01\0\0\x01\0\x01\0\0") + seg(0xDB, b"\0" + bytes([8] * 64)) +
            seg(0xC0, struct.pack(">BHHB", 8, h, w, 1) + b"\x01\x11\x00") +
            seg(0xC4, b"\x00" + bytes([0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0]) + bytes(range(12))) +
            seg(0xC4, b"\x10" + bytes([1, 1] + [0] * 14) + b"\x00\xF0") +
            seg(0xDA, b"\x01\x01\x00\x00\x3F\x00") + bytes(out) + b"\xFF\xD9")


COMIC_INFO = """<?xml version="1.0" encoding="utf-8"?>
<ComicInfo xmlns:xsd="http://www.w3.org/2001/XMLSchema" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
  <Title>The Probe</Title>
  <Series>Explorer2 Tests</Series>
  <Number>7</Number>
  <Summary>A made-up issue for checking what a file manager does with a comic book.</Summary>
  <Year>2026</Year>
  <Writer>Nobody In Particular</Writer>
  <LanguageISO>en</LanguageISO>
  <PageCount>7</PageCount>
</ComicInfo>
"""


# ------------------------------------------------------------------------------ containers
def make_zip(members, method) -> bytes:
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", method) as z:
        for name, data in members:
            info = zipfile.ZipInfo(name, (2026, 12, 24, 12, 0, 0))
            info.compress_type = zipfile.ZIP_STORED if name.endswith("/") else method
            z.writestr(info, data)
    return buf.getvalue()


def make_tar(members, fmt=tarfile.USTAR_FORMAT) -> bytes:
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w", format=fmt) as t:
        for name, data in members:
            info = tarfile.TarInfo(name.rstrip("/"))
            info.mtime = 1798113600
            if name.endswith("/"):
                info.type = tarfile.DIRTYPE
                t.addfile(info)
            else:
                info.size = len(data)
                t.addfile(info, io.BytesIO(data))
    return buf.getvalue()


def number_7z(v) -> bytes:
    """7z's variable-length number: the count of leading 1 bits of the first byte says how many bytes follow"""
    for extra in range(8):
        if v < (1 << (7 * (extra + 1))):
            first = ((0xFF << (8 - extra)) & 0xFF) | (v >> (8 * extra))
            return bytes([first]) + (v & ((1 << (8 * extra)) - 1)).to_bytes(extra, "little")
    return b"\xFF" + v.to_bytes(8, "little")


def make_7z_solid_lzma2(members) -> bytes:
    """7z archive of one solid folder (every file in one LZMA2 stream), with a plain (not packed) header"""
    plain = b"".join(d for _, d in members)
    packed = lzma.compress(plain, format=lzma.FORMAT_RAW, filters=[{"id": lzma.FILTER_LZMA2, "dict_size": 1 << 20}])
    n = number_7z
    h = b"\x01\x04"                                                                # Header, MainStreamsInfo
    h += b"\x06" + n(0) + n(1) + b"\x09" + n(len(packed)) + b"\x00"                # PackInfo: one stream
    h += b"\x07\x0B" + n(1) + b"\x00" + n(1) + b"\x21\x21\x01\x10"                 # one folder, one coder: LZMA2, 1 MiB
    h += b"\x0C" + n(len(plain)) + b"\x00"                                         # its unpacked size
    h += b"\x08\x0D" + n(len(members))                                             # SubStreamsInfo: files in the folder
    if len(members) > 1:
        h += b"\x09" + b"".join(n(len(d)) for _, d in members[:-1])
    h += b"\x0A\x01" + b"".join(struct.pack("<I", zlib.crc32(d)) for _, d in members) + b"\x00"
    h += b"\x00"
    names = b"".join(name.encode("utf-16-le") + b"\0\0" for name, _ in members)
    h += b"\x05" + n(len(members)) + b"\x11" + n(len(names) + 1) + b"\x00" + names + b"\x00"   # FilesInfo: names
    h += b"\x00"
    start = struct.pack("<QQI", len(packed), len(h), zlib.crc32(h))
    return b"7z\xBC\xAF\x27\x1C\x00\x04" + struct.pack("<I", zlib.crc32(start)) + start + packed + h


def rar_vint(v) -> bytes:
    out = bytearray()
    while True:
        out.append((v & 0x7F) | (0x80 if v > 0x7F else 0))
        v >>= 7
        if not v:
            return bytes(out)


def make_rar5_stored(members) -> bytes:
    """RAR 5 archive whose files are stored (method 0)"""
    def block(body, data=b""):
        sized = rar_vint(len(body)) + body
        return struct.pack("<I", zlib.crc32(sized)) + sized + data

    v = rar_vint
    out = b"Rar!\x1A\x07\x01\x00" + block(v(1) + v(0) + v(0))                      # main archive header
    for name, data in members:
        is_dir = name.endswith("/")
        raw = name.rstrip("/").encode("utf-8")
        body = (v(2) + v(0x02) + v(0 if is_dir else len(data)) + v((0x01 if is_dir else 0) | 0x04) +
                v(0 if is_dir else len(data)) + v(0x10 if is_dir else 0x20) +
                struct.pack("<I", 0 if is_dir else zlib.crc32(data)) + v(0) + v(0) + v(len(raw)) + raw)
        out += block(body, b"" if is_dir else data)
    return out + block(v(5) + v(0) + v(0))                                         # end of archive


def make_rar4_stored(members) -> bytes:
    """RAR 4 (2.9 format) archive whose files are stored (method 0x30)"""
    def crc16(b):
        return struct.pack("<H", zlib.crc32(b) & 0xFFFF)

    main = b"\x73" + struct.pack("<HH", 0, 13) + b"\0" * 6
    out = b"Rar!\x1A\x07\x00" + crc16(main) + main
    for name, data in members:
        if name.endswith("/"):
            continue
        raw = name.replace("/", "\\").encode("cp437", "replace")
        head = (b"\x74" + struct.pack("<HH", 0x8000, 32 + len(raw)) +
                struct.pack("<IIBIIBBHI", len(data), len(data), 2, zlib.crc32(data),
                            (46 << 25) | (12 << 21) | (24 << 16) | (12 << 11), 20, 0x30, len(raw), 0x20) + raw)
        out += crc16(head) + head + data
    end = b"\x7B" + struct.pack("<HH", 0x4000, 7)
    return out + crc16(end) + end


# ------------------------------------------------------------------------------ the samples
def gen_comic_samples(out_dir: Path, created: list) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)

    # In an order no reader wants: page2 belongs before page10, and the cover in front
    out_of_order = [("page10.png", png(10)), ("page2.png", png(2)), ("page1.png", png(1)), ("page11.png", png(11)),
                    ("page9.png", png(9)), ("cover.jpg", jpeg(0)), ("page3.jpg", jpeg(3))]
    # Chapters as folders, a loose cover beside them, and what macOS and Windows leave behind in a packed folder
    chapters = [("Chapter 2/1.png", png(21)), ("Chapter 2/2.png", png(22)), ("Chapter 10/1.png", png(101)),
                ("Chapter 10/10.png", png(110)), ("Chapter 10/2.png", png(102)), ("Chapter 1/1.png", png(11)),
                ("cover.png", png(0)), ("ComicInfo.xml", COMIC_INFO.encode()), ("Thumbs.db", b"\xD0\xCF\x11\xE0junk"),
                ("__MACOSX/._cover.png", b"\0\x05\x16\x07junk"), (".DS_Store", b"\0\0\0\x01Bud1")]
    one_folder = [("The Probe 007 (2026)/", b"")] + [("The Probe 007 (2026)/%03d.jpg" % k, jpeg(k)) for k in range(1, 6)]
    world_names = [("Zażółć gęślą jaźń/strona 1.png", png(1)), ("Zażółć gęślą jaźń/strona 2.png", png(2)),
                   ("日本語/ページ01.png", png(3))]

    samples = [
        ("comic_pages_out_of_order.cbz", make_zip(out_of_order, zipfile.ZIP_STORED)),
        ("comic_chapters_and_leftovers.cbz", make_zip(chapters, zipfile.ZIP_DEFLATED)),
        ("comic_one_folder.cbt", make_tar(one_folder)),
        ("comic_polish_japanese_names.cbt", make_tar(world_names, tarfile.PAX_FORMAT)),
        ("comic_solid_lzma2.cb7", make_7z_solid_lzma2(out_of_order)),
        ("comic_stored_rar5.cbr", make_rar5_stored(out_of_order)),
        ("comic_stored_rar4.cbr", make_rar4_stored(out_of_order)),
        ("comic_rar5_named_cbz.cbz", make_rar5_stored(one_folder)),          # common in the wild: a RAR named .cbz
    ]
    for name, data in samples:
        p = out_dir / name
        p.write_bytes(data)
        created.append(p)


def main() -> int:
    repo_root = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent
    created = []
    gen_comic_samples(repo_root / "testdata" / "archives", created)
    print(f"Generated {len(created)} sample files:")
    for p in created:
        print(f"  {p.relative_to(repo_root).as_posix()} ({p.stat().st_size} B)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
