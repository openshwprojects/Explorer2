#!/usr/bin/env python3
"""Generates the samples of the caption, lyrics, lossless-audio and LZMA-stream readers:

    testdata/docs/      .lrc  .sbv  .ttml  .dfxp  .smi
    testdata/audio/     .ape  .dsf  .tta  .amr  .awb
    testdata/archives/  .lzma  .lz  .tar.lz  .tlz

Every file is built from the published description of its format; nothing is copied from elsewhere.
The audio files carry correct headers and tags around placeholder audio bytes: the readers list what a
file says about itself and do not decode the sound.

Usage:
    python tools/generate_samples_captions_audio.py
    python tools/generate_samples_captions_audio.py <repo_root>
"""

import io
import lzma
import struct
import sys
import tarfile
import zlib
from pathlib import Path


# ------------------------------------------------------------------------------ tags
def id3v2_tag(frames) -> bytes:
    """ID3v2.3 tag of text frames [(id, text), ...]"""
    body = b""
    for frame_id, text in frames:
        payload = b"\x00" + text.encode("latin-1")
        body += frame_id.encode("ascii") + struct.pack(">IH", len(payload), 0) + payload
    size = len(body)
    syncsafe = bytes([(size >> 21) & 0x7F, (size >> 14) & 0x7F, (size >> 7) & 0x7F, size & 0x7F])
    return b"ID3\x03\x00\x00" + syncsafe + body


def apev2_tag(items) -> bytes:
    """APEv2 tag with header and footer, of text items [(key, value), ...]"""
    body = b""
    for key, value in items:
        v = value.encode("utf-8")
        body += struct.pack("<II", len(v), 0) + key.encode("ascii") + b"\x00" + v
    size = len(body) + 32

    def block(flags: int) -> bytes:
        return b"APETAGEX" + struct.pack("<IIII", 2000, size, len(items), flags) + b"\x00" * 8

    return block(0xA0000000) + body + block(0x80000000)


def placeholder_audio(n: int, seed: int) -> bytes:
    out = bytearray()
    x = seed
    for _ in range(n):
        x = (x * 1103515245 + 12345) & 0x7FFFFFFF
        out.append((x >> 16) & 0xFF)
    return bytes(out)


# ------------------------------------------------------------------------------ captions and lyrics
def gen_caption_samples(docs_dir: Path, created: list):
    docs_dir.mkdir(parents=True, exist_ok=True)

    lrc = (
        "[ti:Northern Lights]\n"
        "[ar:Explorer2 Ensemble]\n"
        "[al:Test Signals]\n"
        "[by:tools/generate_samples_captions_audio.py]\n"
        "[length:01:12]\n"
        "[offset:+250]\n"
        "\n"
        "[00:12.00]The sky begins to glow\n"
        "[00:17.20][00:48.60]Green fire above the snow\n"
        "[00:21.10]<00:21.10>Colours <00:22.00>start <00:22.90>to flow\n"
        "[00:27.345]Silent and slow\n"
        "[01:05.00]\n"
    )
    p = docs_dir / "karaoke_lyrics.lrc"
    p.write_bytes(lrc.encode("utf-8"))
    created.append(p)

    sbv = (
        "0:00:01.000,0:00:03.500\n"
        "Welcome to the channel.\n"
        "\n"
        "0:00:04.200,0:00:07.000\n"
        "Today we look at a file manager\n"
        "that opens a thousand formats.\n"
        "\n"
        "0:01:10.250,0:01:12.000\n"
        "[music]\n"
    )
    p = docs_dir / "video_captions.sbv"
    p.write_bytes(sbv.encode("utf-8"))
    created.append(p)

    ttml = (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<tt xmlns="http://www.w3.org/ns/ttml" xmlns:ttp="http://www.w3.org/ns/ttml#parameter"\n'
        '    xmlns:tts="http://www.w3.org/ns/ttml#styling" xml:lang="en" ttp:frameRate="25">\n'
        "  <head>\n"
        "    <metadata><ttm:title xmlns:ttm=\"http://www.w3.org/ns/ttml#metadata\">Harbour Documentary</ttm:title></metadata>\n"
        '    <styling><style xml:id="s1" tts:color="white" tts:fontSize="100%"/></styling>\n'
        "  </head>\n"
        "  <body>\n"
        "    <div>\n"
        '      <p begin="00:00:01.000" end="00:00:03.500" style="s1">The harbour wakes before dawn.</p>\n'
        '      <p begin="00:00:04:00" end="00:00:06:12">Boats leave<br/>with the <span tts:fontStyle="italic">tide</span>.</p>\n'
        '      <p begin="7.5s" dur="2s">Gulls follow &amp; wait.</p>\n'
        '      <p begin="250f" end="300f">Nets come up full.</p>\n'
        "    </div>\n"
        "  </body>\n"
        "</tt>\n"
    )
    p = docs_dir / "broadcast_captions.ttml"
    p.write_bytes(ttml.encode("utf-8"))
    created.append(p)

    dfxp = (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<tt xmlns="http://www.w3.org/2006/10/ttaf1" xmlns:ttp="http://www.w3.org/2006/10/ttaf1#parameter"\n'
        '    xml:lang="pl" ttp:tickRate="10000000">\n'
        "  <body><div>\n"
        '    <p begin="10000000t" end="35000000t">Port budzi si\u0119 przed \u015bwitem.</p>\n'
        '    <p begin="00:00:04.000" end="00:00:06.480">\u0141odzie wyp\u0142ywaj\u0105 z odp\u0142ywem.</p>\n'
        "  </div></body>\n"
        "</tt>\n"
    )
    p = docs_dir / "player_captions.dfxp"
    p.write_bytes(dfxp.encode("utf-8"))
    created.append(p)

    smi = (
        "<SAMI>\n"
        "<HEAD>\n"
        "<TITLE>Lighthouse Keeper</TITLE>\n"
        '<STYLE TYPE="text/css">\n'
        "<!--\n"
        "P { font-family: Arial; color: white; }\n"
        ".ENUSCC { Name: English; lang: en-US; }\n"
        ".PLPLCC { Name: Polski; lang: pl-PL; }\n"
        "-->\n"
        "</STYLE>\n"
        "</HEAD>\n"
        "<BODY>\n"
        "<SYNC Start=1000><P Class=ENUSCC>The lamp is lit at dusk.<P Class=PLPLCC>Lamp&#281; zapala si&#281; o zmierzchu.\n"
        "<SYNC Start=3500><P Class=ENUSCC>&nbsp;<P Class=PLPLCC>&nbsp;\n"
        "<SYNC Start=5000><P Class=ENUSCC>Ships pass<br>far below.\n"
        "<SYNC Start=8200><P Class=ENUSCC>&nbsp;\n"
        "</BODY>\n"
        "</SAMI>\n"
    )
    p = docs_dir / "bilingual_captions.smi"
    p.write_bytes(smi.encode("utf-8"))
    created.append(p)


# ------------------------------------------------------------------------------ audio
def build_ape() -> bytes:
    """Monkey's Audio 3.99: descriptor, header, seek table, stored WAV header, frames, APEv2 tag"""
    sample_rate, channels, bits = 44100, 2, 16
    blocks_per_frame = 73728 * 4
    total_frames, final_frame_blocks = 3, 51840
    total_blocks = (total_frames - 1) * blocks_per_frame + final_frame_blocks
    frames = [placeholder_audio(n, 7 + i) for i, n in enumerate((412, 398, 96))]
    frame_data = b"".join(frames)
    pcm_bytes = total_blocks * channels * bits // 8
    wav_header = (b"RIFF" + struct.pack("<I", 36 + pcm_bytes) + b"WAVEfmt "
                  + struct.pack("<IHHIIHH", 16, 1, channels, sample_rate, sample_rate * channels * bits // 8,
                                channels * bits // 8, bits)
                  + b"data" + struct.pack("<I", pcm_bytes))
    seek_table_bytes = total_frames * 4
    header = struct.pack("<HHIIIHHI", 2000, 0, blocks_per_frame, final_frame_blocks, total_frames,
                         bits, channels, sample_rate)
    first_frame = 52 + len(header) + seek_table_bytes + len(wav_header)
    seek, at = b"", first_frame
    for f in frames:
        seek += struct.pack("<I", at)
        at += len(f)
    md5 = bytes(range(0x10, 0x20))
    descriptor = (b"MAC " + struct.pack("<HH", 3990, 0)
                  + struct.pack("<IIIIIII", 52, len(header), seek_table_bytes, len(wav_header), len(frame_data), 0, 0)
                  + md5)
    tag = apev2_tag([("Title", "Glacier Meltwater"), ("Artist", "Explorer2 Ensemble"),
                     ("Album", "Test Signals"), ("Year", "2026"), ("Track", "3/9")])
    return descriptor + header + seek + wav_header + frame_data + tag


def build_dsf() -> bytes:
    """DSD Stream File: DSD64 stereo, two 4096-byte blocks per channel, an ID3v2 tag at the end"""
    channels, rate, block = 2, 2822400, 4096
    sample_count = 2 * block * 8 - 1024
    data = (b"\x69" * block + b"\x96" * block) * 2  # the idle pattern of a silent DSD stream
    fmt = b"fmt " + struct.pack("<QIIIIIIQII", 52, 1, 0, 2, channels, rate, 1, sample_count, block, 0)
    data_chunk = b"data" + struct.pack("<Q", 12 + len(data)) + data
    tag = id3v2_tag([("TIT2", "Tide Pools"), ("TPE1", "Explorer2 Ensemble"), ("TALB", "Test Signals"), ("TYER", "2026")])
    metadata_at = 28 + len(fmt) + len(data_chunk)
    head = b"DSD " + struct.pack("<QQQ", 28, metadata_at + len(tag), metadata_at)
    return head + fmt + data_chunk + tag


def build_tta() -> bytes:
    """True Audio: ID3v2 tag, TTA1 header with CRC, seek table with CRC, frames, APEv2 tag"""
    channels, bits, rate, samples = 2, 16, 48000, 120000
    frame_len = 256 * rate // 245
    frame_count = -(-samples // frame_len)
    frames = [placeholder_audio(260 + 13 * i, 31 + i) for i in range(frame_count)]
    header = b"TTA1" + struct.pack("<HHHII", 1, channels, bits, rate, samples)
    header += struct.pack("<I", zlib.crc32(header))
    seek = b"".join(struct.pack("<I", len(f)) for f in frames)
    seek += struct.pack("<I", zlib.crc32(seek))
    lead = id3v2_tag([("TIT2", "Shoreline"), ("TPE1", "Explorer2 Ensemble")])
    tail = apev2_tag([("Title", "Shoreline"), ("Album", "Test Signals"), ("Genre", "Field Recording")])
    return lead + header + seek + b"".join(frames) + tail


AMR_NB_BYTES = [13, 14, 16, 18, 20, 21, 27, 32, 6]
AMR_WB_BYTES = [18, 24, 33, 37, 41, 47, 51, 59, 61, 6]


def build_amr(wide: bool) -> bytes:
    """AMR / AMR-WB storage format: the magic line, then one frame per 20 ms"""
    sizes = AMR_WB_BYTES if wide else AMR_NB_BYTES
    sid = 9 if wide else 8
    # speech at the top rate, a quieter stretch at a lower one, then comfort noise and silence
    plan = ([8] * 60 + [2] * 30 + [sid] * 4 + [15] * 6) if wide else ([7] * 60 + [4] * 30 + [sid] * 4 + [15] * 6)
    out = bytearray(b"#!AMR-WB\n" if wide else b"#!AMR\n")
    for i, frame_type in enumerate(plan):
        size = 1 if frame_type == 15 else sizes[frame_type]
        out.append((frame_type << 3) | 0x04)  # quality bit set: the frame is good
        out += placeholder_audio(size - 1, 101 + i)
    return bytes(out)


def gen_audio_samples(audio_dir: Path, created: list):
    audio_dir.mkdir(parents=True, exist_ok=True)
    for name, data in (
        ("lossless_album_track.ape", build_ape()),
        ("sacd_stereo_dsd64.dsf", build_dsf()),
        ("field_recording.tta", build_tta()),
        ("voice_memo.amr", build_amr(False)),
        ("wideband_call.awb", build_amr(True)),
    ):
        p = audio_dir / name
        p.write_bytes(data)
        created.append(p)


# ------------------------------------------------------------------------------ LZMA streams
def lzma_alone(data: bytes) -> bytes:
    """An .lzma file as LZMA Utils wrote it: 13-byte header (size unknown), stream with an end marker"""
    return lzma.compress(data, format=lzma.FORMAT_ALONE,
                         filters=[{"id": lzma.FILTER_LZMA1, "preset": 6, "dict_size": 1 << 20}])


def lzip_member(data: bytes, dict_log2: int = 20) -> bytes:
    """One lzip member: header, the same LZMA stream with its end marker, CRC-32, data size, member size"""
    stream = lzma_alone(data)[13:]
    member_size = 6 + len(stream) + 20
    return (b"LZIP\x01" + bytes([dict_log2]) + stream
            + struct.pack("<IQQ", zlib.crc32(data), len(data), member_size))


def source_tar() -> bytes:
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.USTAR_FORMAT) as tar:
        for name, text in (
            ("project/README.txt", "A small source tree packed for the LZMA stream readers.\n"),
            ("project/src/main.c", "#include <stdio.h>\n\nint main(void) {\n    puts(\"hello\");\n    return 0;\n}\n"),
            ("project/Makefile", "all:\n\tcc -O2 -o hello src/main.c\n"),
        ):
            data = text.encode("utf-8")
            info = tarfile.TarInfo(name)
            info.size = len(data)
            info.mtime = 1767225600  # 2026-01-01 00:00:00 UTC
            info.mode = 0o644
            info.uname = info.gname = "explorer2"
            tar.addfile(info, io.BytesIO(data))
    return buf.getvalue()


NOTES = ("Release notes\n=============\n\n"
         + "".join(f"- item {i}: the stream readers unpack this line again and again\n" for i in range(1, 25)))


def gen_archive_samples(arc_dir: Path, created: list):
    arc_dir.mkdir(parents=True, exist_ok=True)
    notes = NOTES.encode("utf-8")
    tar = source_tar()
    half = len(notes) // 2
    for name, data in (
        ("release_notes.txt.lzma", lzma_alone(notes)),
        ("source_tree.tlz", lzma_alone(tar)),
        # two members, as "lzip -b" or a concatenation of two files gives
        ("release_notes.txt.lz", lzip_member(notes[:half]) + lzip_member(notes[half:])),
        ("source_tree.tar.lz", lzip_member(tar)),
    ):
        p = arc_dir / name
        p.write_bytes(data)
        created.append(p)


def main() -> int:
    repo_root = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent
    td_root = repo_root / "testdata"
    created = []
    gen_caption_samples(td_root / "docs", created)
    gen_audio_samples(td_root / "audio", created)
    gen_archive_samples(td_root / "archives", created)
    print(f"Generated {len(created)} sample files:")
    for p in created:
        print(f"  {p.relative_to(repo_root).as_posix()} ({p.stat().st_size} B)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
