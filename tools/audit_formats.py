#!/usr/bin/env python3
"""Audits the format readers under src/formats/ without building anything:

  1. headers nobody includes (a reader that was written and never wired in)
  2. headers that have grown too large for the shared `common` folder (a "god file" in the making)
  3. functions whose bodies are identical in more than one place (code that should be shared)
  4. the extensions the readers claim, and which of them have neither a sample in testdata/ nor a
     mention in the self-tests

The exit code is 1 when check 1 or 2 finds something, so the script can guard a build; checks 3 and 4
only report.

Usage:
    python tools/audit_formats.py                 summary
    python tools/audit_formats.py --list          also every duplicate group and every uncovered extension
    python tools/audit_formats.py --max-common-kb 120
"""

import argparse
import collections
import hashlib
import os
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "src"
FORMATS = SRC / "formats"

# Files of src/ that name the extensions each viewer opens
READER_FILES = re.compile(r"(ArchiveReaders|DocReaders|EdaReaders|Mesh3DReaders|ImageReaders|ImageFormatLoader|"
                          r"ImageExtensions|ArchiveExplorer|EdaViewer|Model3DViewer|SpreadsheetDocViewer|Types|"
                          r"PdfViewer|MediaPlayer|ImageCache)")
DOMAINS = (("Archive", "Archives"), ("Doc", "Documents"), ("Spreadsheet", "Documents"), ("Pdf", "Documents"),
           ("Eda", "Electronics"), ("Mesh3D", "3D models"), ("Model3D", "3D models"), ("Image", "Images"),
           ("Media", "Media"), ("Types", "Media"))
# Format headers whose own list of extensions a reader file takes over by calling them (path under src/, domain)
EXTENSION_LISTS_IN_HEADERS = (("formats/archives/ComicBook.h", "Archives"),)
# Files that hold nothing but lists of extensions, as arrays of string literals (path under src/, domain)
EXTENSION_ARRAYS = (("MediaExtensions.h", "Media"),)
# Shared headers that may pass the size limit because they are one subject (none at present; the largest,
# FontOutlineCommon.h, is the SFNT font engine at 83 KB)
LARGE_COMMON_ALLOWED = set()


def read(path: Path) -> str:
    return path.read_text(encoding="utf-8", errors="replace")


def find_orphans():
    headers = {p.relative_to(SRC).as_posix(): p for p in FORMATS.rglob("*.h")}
    included = set()
    include = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.M)
    sources = [p for p in SRC.iterdir() if p.suffix in (".cpp", ".h")] + list(headers.values())
    linux = ROOT / "linux"
    if linux.is_dir():
        sources += [p for p in linux.rglob("*") if p.suffix in (".cpp", ".h")]
    src_text = SRC.as_posix().rstrip("/") + "/"
    for path in sources:
        for m in include.finditer(read(path)):
            target = m.group(1)
            for base in (SRC, path.parent):
                cand = os.path.normpath(os.path.join(base, target)).replace("\\", "/")
                if cand.startswith(src_text) and cand[len(src_text):] in headers:
                    included.add(cand[len(src_text):])
    return headers, sorted(h for h in headers if h not in included)


def find_large_common(headers, max_kb):
    large = []
    for rel, path in headers.items():
        if "/common/" in rel and path.name not in LARGE_COMMON_ALLOWED and path.stat().st_size > max_kb * 1024:
            large.append((rel, path.stat().st_size // 1024))
    return sorted(large, key=lambda x: -x[1])


SIGNATURE = re.compile(r"^(?:static\s+|inline\s+|constexpr\s+|E2_\w+\s+)*[\w:<>,\*&\s]+?[\s\*&](\w+)\s*\([^;{]*\)\s*"
                       r"(?:const\s*)?(?:noexcept\s*)?\{\s*$")


def find_duplicates(min_lines):
    groups = collections.defaultdict(list)
    scanned = 0
    for path in SRC.rglob("*"):
        if path.suffix not in (".h", ".cpp") or path.name.startswith(("FormatTests", "SelfTest", "BrotliStaticDict")):
            continue
        lines = read(path).split("\n")
        i = 0
        while i < len(lines):
            line = lines[i].rstrip()
            match = SIGNATURE.match(line) if line[:1] not in (" ", "\t", "}", "#", "/", "") else None
            if match:
                j = i + 1
                while j < len(lines) and not lines[j].startswith("}"):
                    j += 1
                body = [re.sub(r"\s+", " ", x.strip()) for x in lines[i + 1:j] if x.strip() and not x.strip().startswith("//")]
                scanned += 1
                if len(body) >= min_lines:
                    digest = hashlib.md5("\n".join(body).encode()).hexdigest()
                    groups[digest].append((path.relative_to(SRC).as_posix(), i + 1, match.group(1), len(body)))
                i = j
            i += 1
    dups = sorted((g for g in groups.values() if len(g) > 1), key=lambda g: -g[0][3] * (len(g) - 1))
    return scanned, dups


def find_extensions():
    compare = re.compile(r'(?:\bext\w*|\bextLower|\be)\s*==\s*L"(\.[A-Za-z0-9_\-+.]+)"')
    table = re.compile(r'\{\s*L"(\.[a-z0-9_\-+.]+)"\s*,')
    by_domain = collections.defaultdict(set)
    in_tables = set()
    for path in SRC.iterdir():
        if path.suffix not in (".cpp", ".h") or not READER_FILES.match(path.name):
            continue
        domain = next((label for prefix, label in DOMAINS if path.name.startswith(prefix)), path.name)
        text = read(path)
        by_domain[domain].update(m.group(1).lower() for m in compare.finditer(text))
        found = {m.group(1).lower() for m in table.finditer(text)}
        by_domain[domain].update(found)
        in_tables |= found
    for rel, domain in EXTENSION_LISTS_IN_HEADERS:
        by_domain[domain].update(m.group(1).lower() for m in compare.finditer(read(SRC / rel)))
    literal = re.compile(r'L"(\.[a-z0-9_\-+]+)"')
    for rel, domain in EXTENSION_ARRAYS:
        by_domain[domain].update(m.group(1) for m in literal.finditer(read(SRC / rel)))
    return by_domain, in_tables


def find_uncovered(all_exts):
    tests = "".join(read(p) for p in SRC.iterdir() if p.name.startswith(("FormatTests", "SelfTest"))).lower()
    samples = set()
    sample_files = 0
    for path in (ROOT / "testdata").rglob("*"):
        if path.is_file():
            sample_files += 1
            name = path.name.lower()
            samples.add(path.suffix.lower())
            if name.endswith(".nii.gz"):
                samples.add(".nii.gz")
    uncovered = []
    for ext in sorted(all_exts):
        in_name = re.compile(r"[a-z0-9_\-]" + re.escape(ext) + r"(?![a-z0-9_])")
        literal = 'l"' + ext + '"'
        if ext not in samples and not in_name.search(tests) and literal not in tests:
            uncovered.append(ext)
    return samples, sample_files, uncovered


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--list", action="store_true", help="print every duplicate group and uncovered extension")
    ap.add_argument("--max-common-kb", type=int, default=100, help="size limit of a header in formats/common (default 100)")
    ap.add_argument("--min-dup-lines", type=int, default=6, help="smallest function body counted as a duplicate (default 6)")
    args = ap.parse_args()

    headers, orphans = find_orphans()
    total_kb = sum(p.stat().st_size for p in headers.values()) // 1024
    print(f"format headers: {len(headers)} ({total_kb} KB)")
    print(f"1. headers nobody includes: {len(orphans)}")
    for rel in orphans:
        print("     " + rel)

    large = find_large_common(headers, args.max_common_kb)
    print(f"2. shared headers over {args.max_common_kb} KB: {len(large)}")
    for rel, kb in large:
        print(f"     {rel} ({kb} KB)")
    biggest = sorted(headers.items(), key=lambda kv: -kv[1].stat().st_size)[:5]
    print("   largest headers: " + ", ".join(f"{p.name} {p.stat().st_size // 1024} KB" for _, p in biggest))

    scanned, dups = find_duplicates(args.min_dup_lines)
    redundant = sum(g[0][3] * (len(g) - 1) for g in dups)
    print(f"3. functions with an identical body elsewhere (>= {args.min_dup_lines} lines): {len(dups)} groups, "
          f"{redundant} redundant lines, of {scanned} functions")
    for g in (dups if args.list else dups[:5]):
        print(f"     {g[0][3]:3} lines x{len(g)}: " + " | ".join(f"{name}@{Path(p).name}:{ln}" for p, ln, name, _ in g[:6]))

    by_domain, in_tables = find_extensions()
    all_exts = set().union(*by_domain.values()) if by_domain else set()
    samples, sample_files, uncovered = find_uncovered(all_exts)
    print(f"4. extensions the readers claim: {len(all_exts)} ("
          + ", ".join(f"{k} {len(v)}" for k, v in sorted(by_domain.items())) + ")")
    print(f"   named in a dispatch table: {len(in_tables)}; the rest in hand-written comparisons")
    print(f"   testdata: {sample_files} files, {len(samples)} extensions")
    print(f"   with a sample or a mention in the self-tests: {len(all_exts) - len(uncovered)}; with neither: {len(uncovered)}")
    if args.list:
        print("     " + " ".join(uncovered))

    return 1 if (orphans or large) else 0


if __name__ == "__main__":
    raise SystemExit(main())
