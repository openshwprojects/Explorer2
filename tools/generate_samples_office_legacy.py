#!/usr/bin/env python3
"""Generates the office samples that the older binary formats and the awkward cases need:

    testdata/docs/  office_*.xls .xlt .xltm .ots .doc .docx .odt .rtf .csv

Written with the standard library, from the published descriptions of the formats ([MS-CFB], [MS-XLS], [MS-DOC],
ECMA-376, OpenDocument):

  * Excel 97-2003 workbooks (BIFF8 in an OLE2 container): dates, times and percentages that are numbers with a
    number format, a sheet that is hidden, a row far down, the 1904 date system, a FILEPASS record
  * an Excel 5.0/95 workbook (BIFF5) whose 8-bit text is in code page 1250
  * Word 97-2003 documents with a footnote and a header and footer after the body, and one marked as encrypted
  * a Word 6.0/95 document in Polish (8-bit text in code page 1250)
  * a .docx with header, footer, footnote, endnote, comment, title and author
  * files that need a password: .docx (an OLE2 container holding EncryptedPackage), .odt (encryption-data in the
    manifest)
  * office files that carry the extension of another format of the family

None of these binary files was written by an office suite: they exercise the readers on the structures named
above, no more.

Usage:
    python tools/generate_samples_office_legacy.py
    python tools/generate_samples_office_legacy.py <repo_root>
"""

import io
import struct
import sys
import zipfile
from pathlib import Path

POLISH = "Zażółć gęślą jaźń"
XML = '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n'


def make_zip(parts, stored_first=None):
    bio = io.BytesIO()
    with zipfile.ZipFile(bio, "w", zipfile.ZIP_DEFLATED) as z:
        if stored_first:
            z.writestr(zipfile.ZipInfo(stored_first[0]), stored_first[1], zipfile.ZIP_STORED)
        for name, data in parts.items():
            z.writestr(zipfile.ZipInfo(name), data, zipfile.ZIP_DEFLATED)
    return bio.getvalue()


# ------------------------------------------------------------------------------ OLE2 compound file ([MS-CFB], v3)
def make_ole2(streams):
    """streams: {name: bytes}. Each stream is padded to 4096 bytes or more, so that none lives in the mini stream."""
    sector = 512
    end, free, fat_sector, none = 0xFFFFFFFE, 0xFFFFFFFF, 0xFFFFFFFD, 0xFFFFFFFF
    names = sorted(streams, key=lambda n: (len(n), n.upper()))
    blobs = []
    for n in names:
        b = streams[n].ljust(4096, b"\0")
        blobs.append(b.ljust((len(b) + sector - 1) // sector * sector, b"\0"))
    stream_sectors = sum(len(b) // sector for b in blobs)
    dir_sectors = (1 + len(names) + 3) // 4
    fat_sectors = 1
    while fat_sectors * 128 < fat_sectors + dir_sectors + stream_sectors:
        fat_sectors += 1
    fat = [free] * (fat_sectors * 128)
    for i in range(fat_sectors):
        fat[i] = fat_sector
    for i in range(dir_sectors):
        fat[fat_sectors + i] = fat_sectors + i + 1 if i + 1 < dir_sectors else end
    at = fat_sectors + dir_sectors
    starts = []
    for b in blobs:
        count = len(b) // sector
        starts.append(at)
        for i in range(count):
            fat[at + i] = at + i + 1 if i + 1 < count else end
        at += count

    def entry(name, kind, right, child, start, size):
        raw = name.encode("utf-16-le") + b"\0\0"
        return (raw.ljust(64, b"\0") + struct.pack("<HBBIII", len(raw), kind, 1, none, right, child) + bytes(16) +
                struct.pack("<I", 0) + bytes(16) + struct.pack("<III", start, size, 0))

    entries = [entry("Root Entry", 5, none, 1 if names else none, end, 0)]
    for i, n in enumerate(names):
        entries.append(entry(n, 2, i + 2 if i + 1 < len(names) else none, none, starts[i], max(len(streams[n]), 4096)))
    while len(entries) % 4:
        entries.append(bytes(128))
    header = (bytes.fromhex("D0CF11E0A1B11AE1") + bytes(16) + struct.pack("<HHHHH", 0x3E, 3, 0xFFFE, 9, 6) + bytes(6) +
              struct.pack("<IIIIIIIII", 0, fat_sectors, fat_sectors, 0, 4096, end, 0, end, 0))
    header += struct.pack("<109I", *(list(range(fat_sectors)) + [free] * (109 - fat_sectors)))
    return header + struct.pack("<%dI" % len(fat), *fat) + b"".join(entries) + b"".join(blobs)


# ------------------------------------------------------------------------------ Excel 97-2003 (BIFF8)
def record(rid, payload=b""):
    return struct.pack("<HH", rid, len(payload)) + payload


def biff8_string(s, length_bytes=2):
    wide = any(ord(c) > 255 for c in s)
    data = s.encode("utf-16-le") if wide else s.encode("latin-1")
    count = struct.pack("<H", len(s)) if length_bytes == 2 else struct.pack("<B", len(s))
    return count + bytes([1 if wide else 0]) + data


def biff8_workbook(password=False, dates_from_1904=False):
    """Three sheets, the third hidden. Sheet "Faktury":
         row 1: four texts (shared strings, one of them with formatting runs, and a LABEL record)
         row 2: 45000 as a date (built-in format 14), 45000 as a date (custom "yyyy-mm-dd"), 0.425 as a percentage
                (format 10), 45000.75 as date and time (format 22)
         row 3: 123.45 and 678 (MULRK), 2469 (the kept result of a formula), TRUE, #DIV/0!
         row 20,001: 77720000
    """
    def bof(kind):
        return record(0x0809, struct.pack("<HHHHII", 0x0600, kind, 0x0DBB, 0x07CC, 0, 6))

    def xf(number_format):
        return record(0x00E0, struct.pack("<HHHBBBBIIH", 0, number_format, 0x0001, 0x20, 0, 0, 0, 0, 0, 0x20C0))

    def cell(row, col, xf_index):
        return struct.pack("<HHH", row, col, xf_index)

    plain = ["Numer faktury", POLISH, "Arkusz drugi", "Dane ukryte"]
    rich = "Pogrubione"
    shared = (struct.pack("<II", 5, 5) + b"".join(biff8_string(s) for s in plain) +
              struct.pack("<HBH", len(rich), 0x08, 1) + rich.encode("latin-1") + struct.pack("<HH", 1, 0))

    sheet1 = (bof(0x0010) +
              record(0x00FD, cell(0, 0, 0) + struct.pack("<I", 0)) + record(0x00FD, cell(0, 1, 0) + struct.pack("<I", 1)) +
              record(0x00FD, cell(0, 2, 0) + struct.pack("<I", 4)) +
              record(0x0204, cell(0, 3, 0) + biff8_string("Łódź, etykieta")) +
              record(0x0203, cell(1, 0, 1) + struct.pack("<d", 45000.0)) +
              record(0x027E, cell(1, 1, 2) + struct.pack("<I", (45000 << 2) | 2)) +
              record(0x0203, cell(1, 2, 3) + struct.pack("<d", 0.425)) +
              record(0x0203, cell(1, 3, 4) + struct.pack("<d", 45000.75)) +
              record(0x00BD, struct.pack("<HH", 2, 0) + struct.pack("<HI", 0, (12345 << 2) | 3) +
                     struct.pack("<HI", 0, (678 << 2) | 2) + struct.pack("<H", 1)) +
              record(0x0006, cell(2, 2, 0) + struct.pack("<d", 2469.0) + struct.pack("<HI", 0, 0) + b"\0\0") +
              record(0x0205, cell(2, 3, 0) + bytes([1, 0])) + record(0x0205, cell(2, 4, 0) + bytes([0x07, 1])) +
              record(0x0203, cell(20000, 0, 0) + struct.pack("<d", 77720000.0)) +
              record(0x000A))
    sheet2 = bof(0x0010) + record(0x00FD, cell(0, 0, 0) + struct.pack("<I", 2)) + record(0x000A)
    sheet3 = bof(0x0010) + record(0x00FD, cell(0, 0, 0) + struct.pack("<I", 3)) + record(0x000A)
    sheets = [("Faktury", 0), ("Drugi ąę", 0), ("Ukryty", 1)]

    def workbook_globals(offsets):
        g = bof(0x0005)
        if password:
            g += record(0x002F, struct.pack("<HHH", 1, 1, 1) + bytes(48))          # FILEPASS
        g += record(0x0042, struct.pack("<H", 1200))                              # CODEPAGE: UTF-16
        g += record(0x0022, struct.pack("<H", 1 if dates_from_1904 else 0))       # DATEMODE
        g += record(0x041E, struct.pack("<H", 164) + biff8_string("yyyy\\-mm\\-dd"))
        for number_format in (0, 14, 164, 10, 22):
            g += xf(number_format)
        for (name, hidden), offset in zip(sheets, offsets):
            g += record(0x0085, struct.pack("<IBB", offset, hidden, 0) + biff8_string(name, length_bytes=1))
        return g + record(0x00FC, shared) + record(0x000A)

    size = len(workbook_globals([0, 0, 0]))
    return workbook_globals([size, size + len(sheet1), size + len(sheet1) + len(sheet2)]) + sheet1 + sheet2 + sheet3


def biff5_workbook_polish():
    """Excel 5.0/95: one sheet "Arkusz ąę" with two texts and a number; all text is 8-bit, in code page 1250."""
    def bof(kind):
        return record(0x0809, struct.pack("<HHHH", 0x0500, kind, 0x0DBB, 0x07CC))

    def label(row, col, text):
        raw = text.encode("cp1250")
        return record(0x0204, struct.pack("<HHHH", row, col, 0, len(raw)) + raw)

    sheet = (bof(0x0010) + label(0, 0, "Opis: " + POLISH) + label(0, 1, "Łódź") +
             record(0x0203, struct.pack("<HHH", 1, 0, 0) + struct.pack("<d", 1.5)) + record(0x000A))
    name = "Arkusz ąę".encode("cp1250")

    def workbook_globals(offset):
        return (bof(0x0005) + record(0x0042, struct.pack("<H", 1250)) +
                record(0x0085, struct.pack("<IBBB", offset, 0, 0, len(name)) + name) + record(0x000A))

    return workbook_globals(len(workbook_globals(0))) + sheet


# ------------------------------------------------------------------------------ Word 97-2003 and 6.0/95
def word97_document(pieces, body_chars, footnote_chars=0, header_chars=0, password=False):
    """pieces: [(text, is_utf16)] in reading order. Their bytes are stored in the opposite order, as a document
    saved with "fast save" may have them, so only the piece table gives the text."""
    fib = bytearray(0x800)
    struct.pack_into("<HH", fib, 0, 0xA5EC, 0x00C1)
    struct.pack_into("<H", fib, 10, 0x0200 | 0x0004 | (0x0100 if password else 0))    # 1Table, complex, encrypted
    struct.pack_into("<H", fib, 32, 14)
    struct.pack_into("<H", fib, 62, 22)
    struct.pack_into("<iii", fib, 64 + 12, body_chars, footnote_chars, header_chars)
    struct.pack_into("<H", fib, 152, 93)
    text = bytearray()
    offsets = []
    for chars, utf16 in reversed(pieces):
        offsets.append(0x800 + len(text))
        text += chars.encode("utf-16-le") if utf16 else chars.encode("cp1252")
    offsets.reverse()
    positions = [0]
    for chars, _ in pieces:
        positions.append(positions[-1] + len(chars))
    table = b"".join(struct.pack("<I", p) for p in positions)
    for (chars, utf16), offset in zip(pieces, offsets):
        table += struct.pack("<HIH", 0, offset if utf16 else ((offset * 2) | 0x40000000), 0)
    clx = b"\x02" + struct.pack("<I", len(table)) + table
    struct.pack_into("<II", fib, 154 + 33 * 8, 0, len(clx))
    return make_ole2({"WordDocument": bytes(fib) + bytes(text), "1Table": clx})


def word6_document_polish():
    """Word 6.0/95, not "complex": the text lies between fcMin and fcMac, 8-bit, in the code page of the
    document's language (lid 0x0415, Polish: code page 1250)."""
    fib = bytearray(0x300)
    struct.pack_into("<HH", fib, 0, 0xA5DC, 0x0065)
    struct.pack_into("<H", fib, 6, 0x0415)
    text = ("Sprawozdanie roczne\r" + POLISH + " w Łodzi\r").encode("cp1250")
    struct.pack_into("<II", fib, 24, 0x300, 0x300 + len(text))
    return make_ole2({"WordDocument": bytes(fib) + text})


# 8-bit pieces are Windows-1252 (the curly quotes are its bytes 0x93 and 0x94); 0x13 0x14 0x15 frame a field's
# hidden instruction and its shown result; 0x07 ends a table cell, twice in a row a table row
WORD_BODY = [("Regulamin biblioteki\rCzytelnik \u201cwypozycza\u201d trzy ksiazki\r", False),
             ("Tekst w Unicode: " + POLISH + "\r", True),
             ("Strona\x13 HYPERLINK \"http://example.invalid/ukryte\" \x14widoczny odsylacz\x15 dalej\x02\r", False),
             ("Tytul\x07Autor\x07\x07Ostatni akapit tresci\r", False)]
WORD_FOOTNOTE = ("\x02 Przypis dolny o regulaminie\r", False)
WORD_HEADERS = ("Naglowek strony\rStopka strony\r", False)


# ------------------------------------------------------------------------------ OOXML and OpenDocument packages
W = "http://schemas.openxmlformats.org/wordprocessingml/2006/main"
R = "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
PACKAGE_RELS = "http://schemas.openxmlformats.org/package/2006/relationships"
CONTENT_TYPES = "http://schemas.openxmlformats.org/package/2006/content-types"


def relationships(items):
    body = "".join(f'<Relationship Id="rId{i + 1}" Type="{kind}" Target="{target}"/>' for i, (kind, target) in enumerate(items))
    return XML + f'<Relationships xmlns="{PACKAGE_RELS}">{body}</Relationships>'


def docx_with_side_parts():
    def para(text, style=""):
        props = f'<w:pPr><w:pStyle w:val="{style}"/></w:pPr>' if style else ""
        return f"<w:p>{props}<w:r><w:t>{text}</w:t></w:r></w:p>"

    def part(root, inner):
        return XML + f'<w:{root} xmlns:w="{W}" xmlns:r="{R}">{inner}</w:{root}>'

    body = (para("Umowa najmu lokalu", "Heading1") +
            '<w:p><w:r><w:t xml:space="preserve">Wynajmujący oddaje lokal w Łodzi </w:t></w:r>'
            '<w:r><w:footnoteReference w:id="2"/></w:r><w:r><w:endnoteReference w:id="2"/></w:r>'
            '<w:r><w:commentReference w:id="0"/></w:r></w:p>' +
            para("Ostatni akapit umowy") +
            '<w:sectPr><w:headerReference w:type="default" r:id="rId3"/><w:headerReference w:type="first" r:id="rId4"/>'
            '<w:footerReference w:type="default" r:id="rId5"/></w:sectPr>')
    note_separators = ('<w:{0} w:type="separator" w:id="0"><w:p><w:r><w:separator/><w:t>kreska</w:t></w:r></w:p></w:{0}>'
                       '<w:{0} w:type="continuationSeparator" w:id="1"><w:p><w:r><w:t>kreska dalsza</w:t></w:r></w:p></w:{0}>')
    return make_zip({
        "[Content_Types].xml": XML + f'<Types xmlns="{CONTENT_TYPES}"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
                               '<Default Extension="xml" ContentType="application/xml"/><Override PartName="/word/document.xml" '
                               'ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/></Types>',
        "_rels/.rels": relationships([(R + "/officeDocument", "word/document.xml"),
                                      (PACKAGE_RELS + "/metadata/core-properties", "docProps/core.xml")]),
        "word/document.xml": part("document", f"<w:body>{body}</w:body>"),
        "word/_rels/document.xml.rels": relationships([
            (R + "/styles", "styles.xml"), (R + "/footnotes", "footnotes.xml"), (R + "/header", "header1.xml"),
            (R + "/header", "header2.xml"), (R + "/footer", "footer1.xml"), (R + "/comments", "comments.xml"),
            (R + "/endnotes", "endnotes.xml")]),
        "word/styles.xml": part("styles", '<w:style w:type="paragraph" w:styleId="Heading1"><w:name w:val="heading 1"/>'
                                          '<w:pPr><w:outlineLvl w:val="0"/></w:pPr></w:style>'),
        "word/footnotes.xml": part("footnotes", note_separators.format("footnote") +
                                   f'<w:footnote w:id="2">{para("Przypis: czynsz płatny do dziesiątego dnia miesiąca")}</w:footnote>'),
        "word/endnotes.xml": part("endnotes", note_separators.format("endnote") +
                                  f'<w:endnote w:id="2">{para("Przypis końcowy: wzór protokołu w załączniku")}</w:endnote>'),
        "word/header1.xml": part("hdr", para("Kancelaria Nowak i Wspólnicy")),
        "word/header2.xml": part("hdr", para("Kancelaria Nowak i Wspólnicy")),       # the first page repeats it
        "word/footer1.xml": part("ftr", para("Strona umowy, egzemplarz najemcy")),
        "word/comments.xml": part("comments", f'<w:comment w:id="0" w:author="Anna Recenzent">{para("Proszę sprawdzić adres lokalu")}</w:comment>'),
        "docProps/core.xml": XML + '<cp:coreProperties xmlns:cp="http://schemas.openxmlformats.org/package/2006/metadata/core-properties" '
                                   'xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>Umowa najmu 2026</dc:title>'
                                   '<dc:creator>Jan Kowalski</dc:creator></cp:coreProperties>',
    })


def xlsx_package():
    main = "http://schemas.openxmlformats.org/spreadsheetml/2006/main"
    return make_zip({
        "[Content_Types].xml": XML + f'<Types xmlns="{CONTENT_TYPES}"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
                               '<Default Extension="xml" ContentType="application/xml"/><Override PartName="/xl/workbook.xml" '
                               'ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"/></Types>',
        "_rels/.rels": relationships([(R + "/officeDocument", "xl/workbook.xml")]),
        "xl/workbook.xml": XML + f'<workbook xmlns="{main}" xmlns:r="{R}"><sheets><sheet name="Cennik" sheetId="1" r:id="rId1"/></sheets></workbook>',
        "xl/_rels/workbook.xml.rels": relationships([(R + "/worksheet", "worksheets/sheet1.xml"), (R + "/sharedStrings", "sharedStrings.xml")]),
        "xl/sharedStrings.xml": XML + f'<sst xmlns="{main}" count="2" uniqueCount="2"><si><t>Towar</t></si><si><t>Śruba M8 ocynkowana</t></si></sst>',
        "xl/worksheets/sheet1.xml": XML + f'<worksheet xmlns="{main}"><sheetData><row r="1"><c r="A1" t="s"><v>0</v></c></row>'
                                          '<row r="2"><c r="A2" t="s"><v>1</v></c><c r="B2"><v>12.5</v></c></row></sheetData></worksheet>',
    })


ODF_NAMESPACES = ('xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0" '
                  'xmlns:text="urn:oasis:names:tc:opendocument:xmlns:text:1.0" '
                  'xmlns:table="urn:oasis:names:tc:opendocument:xmlns:table:1.0"')


def ods_template():
    mime = "application/vnd.oasis.opendocument.spreadsheet-template"
    content = (XML + f'<office:document-content {ODF_NAMESPACES} office:version="1.2"><office:body><office:spreadsheet>'
               '<table:table table:name="Budżet"><table:table-row><table:table-cell office:value-type="string">'
               '<text:p>Pozycja budżetu</text:p></table:table-cell><table:table-cell office:value-type="string">'
               '<text:p>Kwota w złotych</text:p></table:table-cell></table:table-row></table:table>'
               '</office:spreadsheet></office:body></office:document-content>')
    manifest = (XML + '<manifest:manifest xmlns:manifest="urn:oasis:names:tc:opendocument:xmlns:manifest:1.0">'
                f'<manifest:file-entry manifest:full-path="/" manifest:media-type="{mime}"/>'
                '<manifest:file-entry manifest:full-path="content.xml" manifest:media-type="text/xml"/></manifest:manifest>')
    return make_zip({"content.xml": content, "META-INF/manifest.xml": manifest}, stored_first=("mimetype", mime))


def odt_with_password():
    """The parts of a document saved with a password are enciphered one by one; the manifest says how. The bytes
    of content.xml here are not a real cipher text, only something that is not XML."""
    mime = "application/vnd.oasis.opendocument.text"
    manifest = (XML + '<manifest:manifest xmlns:manifest="urn:oasis:names:tc:opendocument:xmlns:manifest:1.0">'
                f'<manifest:file-entry manifest:full-path="/" manifest:media-type="{mime}"/>'
                '<manifest:file-entry manifest:full-path="content.xml" manifest:media-type="text/xml" manifest:size="512">'
                '<manifest:encryption-data manifest:checksum-type="urn:oasis:names:tc:opendocument:xmlns:manifest:1.0#sha256-1k" '
                'manifest:checksum="AAAA"><manifest:algorithm manifest:algorithm-name="http://www.w3.org/2001/04/xmlenc#aes256-cbc" '
                'manifest:initialisation-vector="AAAA"/><manifest:key-derivation manifest:key-derivation-name="PBKDF2" '
                'manifest:iteration-count="100000" manifest:salt="AAAA"/></manifest:encryption-data></manifest:file-entry>'
                '</manifest:manifest>')
    scrambled = bytes((i * 197 + 91) & 0xFF for i in range(512))
    return make_zip({"content.xml": scrambled, "META-INF/manifest.xml": manifest}, stored_first=("mimetype", mime))


def docx_with_password():
    """A .docx with a password to open it is no ZIP: it is an OLE2 container with the streams EncryptionInfo and
    EncryptedPackage ([MS-OFFCRYPTO]). The package bytes here are not a real cipher text."""
    scrambled = bytes((i * 131 + 17) & 0xFF for i in range(5000))
    return make_ole2({"EncryptionInfo": struct.pack("<HHI", 4, 4, 0x40) + b"<encryption/>",
                      "EncryptedPackage": struct.pack("<Q", 5000) + scrambled})


# ------------------------------------------------------------------------------ the samples
def gen_office_samples(out_dir: Path, created: list):
    out_dir.mkdir(parents=True, exist_ok=True)
    body_chars = sum(len(text) for text, _ in WORD_BODY)
    word97_plain = word97_document(WORD_BODY, body_chars)
    xls = make_ole2({"Workbook": biff8_workbook()})
    docx = docx_with_side_parts()
    xlsx = xlsx_package()

    samples = [
        ("office_xls_dates_percent_hidden_sheet.xls", xls),
        ("office_xls_dates_from_1904.xls", make_ole2({"Workbook": biff8_workbook(dates_from_1904=True)})),
        ("office_xls_password_protected.xls", make_ole2({"Workbook": biff8_workbook(password=True)})),
        ("office_xls_excel95_polish_cp1250.xls", make_ole2({"Book": biff5_workbook_polish()})),
        ("office_doc_word97_footnote_header.doc",
         word97_document(WORD_BODY + [WORD_FOOTNOTE, WORD_HEADERS], body_chars, len(WORD_FOOTNOTE[0]), len(WORD_HEADERS[0]))),
        ("office_doc_word6_polish_cp1250.doc", word6_document_polish()),
        ("office_doc_password_protected.doc", word97_document(WORD_BODY, body_chars, password=True)),
        ("office_docx_notes_headers_comments.docx", docx),
        ("office_docx_password_protected.docx", docx_with_password()),
        ("office_odt_password_protected.odt", odt_with_password()),
        # templates and add-ins: the same containers under other extensions
        ("office_workbook_template.xlt", xls),
        ("office_macro_template.xltm", xlsx),
        ("office_budget_template.ots", ods_template()),
        # common in the wild: the content of one format under the extension of another
        ("office_xlsx_content_named.xls", xlsx),
        ("office_xls_content_named.csv", xls),
        ("office_tab_text_named.xls", "Nazwa\tKwota\r\nPrzelew za czynsz\t1250,00\r\n".encode("utf-8")),
        ("office_doc_content_named.rtf", word97_plain),
        ("office_docx_content_named.doc", docx),
    ]
    for name, data in samples:
        path = out_dir / name
        path.write_bytes(data)
        created.append(path)


def main() -> int:
    repo_root = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent
    created = []
    gen_office_samples(repo_root / "testdata" / "docs", created)
    print(f"Generated {len(created)} sample files:")
    for p in created:
        print(f"  {p.relative_to(repo_root).as_posix()} ({p.stat().st_size} B)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
