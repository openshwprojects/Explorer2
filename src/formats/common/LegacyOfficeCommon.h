#pragma once
// LegacyOfficeCommon.h — OLE2 streams, code page 1252 and paragraphs for the binary DOC, XLS and PPT readers
// Part of DocFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace LegacyOfficeDetail {

using ::Explorer2::ByteIO::RdU16LE;
using ::Explorer2::ByteIO::RdI16LE;
using ::Explorer2::ByteIO::RdU32LE;
using ::Explorer2::ByteIO::RdI32LE;

inline bool ReadStreamByName(const Ole2::CompoundFile& cf, std::wstring_view streamName, std::vector<uint8_t>& outBytes) {
    const Ole2::DirEntry* entry = Ole2::FindStreamCaseInsensitive(cf, streamName);
    if (!entry) return false;
    return Ole2::ExtractStream(cf, *entry, outBytes);
}

// Windows-1252 (CP1252) byte -> UTF-16 code unit, including 0x80..0x9F Word smart quotes, dashes, bullets
inline wchar_t Cp1252ToWide(uint8_t b) {
    static const uint16_t kWin1252_80_9F[32] = {
        0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
        0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
        0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178
    };
    if (b >= 0x80u && b <= 0x9Fu) {
        return static_cast<wchar_t>(kWin1252_80_9F[b - 0x80u]);
    }
    return static_cast<wchar_t>(b);
}

inline std::wstring TrimWideParagraph(std::wstring_view sv) { return ::Explorer2::PathUtils::Trim(sv); }

inline void PushOfficeParagraph(ParsedOfficeDocument& out, std::wstring text, int headingLevel, bool isBullet, bool isTableRow) {
    std::wstring clean = TrimWideParagraph(text);
    if (clean.empty()) return;
    CountDocText(out, clean);
    out.paragraphs.push_back({ std::move(clean), headingLevel, isBullet, isTableRow });
}

// A file that needs a password to open it: its content is enciphered, so a note takes the place of the content.
// `what` names the kind of file, e.g. L"Microsoft Word Document (.doc)". Always true: the file was understood.
inline bool SayPasswordProtected(ParsedOfficeDocument& out, std::wstring what) {
    out.kind = OfficeFileKind::WordDocx;
    out.isSpreadsheet = false;
    out.sheets.clear();
    out.paragraphs.clear();
    out.formatTitle = std::move(what) + L", password-protected";
    PushOfficeParagraph(out, L"This file is protected with a password (it is encrypted). Its content cannot be shown.", 0, false, false);
    out.valid = true;
    return true;
}


} // namespace LegacyOfficeDetail

} // namespace Formats
