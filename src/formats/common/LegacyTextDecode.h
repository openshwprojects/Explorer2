#pragma once
// LegacyTextDecode.h — Latin-1 / code page 1252, fixed ASCII fields and UTF-16 bytes to text
// Part of DocFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailMediaAndScoreDoc {

inline std::wstring Latin1OrCp1252ToWide(const uint8_t* p, size_t len) {
    static const uint16_t kCp1252_80_9F[32] = {
        0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
        0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
        0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178
    };
    std::wstring out;
    out.reserve(len);
    for (size_t i = 0; i < len; ++i) {
        uint8_t b = p[i];
        if (b == 0) break;
        if (b >= 0x80 && b <= 0x9F) out.push_back(static_cast<wchar_t>(kCp1252_80_9F[b - 0x80]));
        else if (b >= 32 || b == '\t' || b == '\n' || b == '\r') out.push_back(static_cast<wchar_t>(b));
    }
    return PathUtils::Trim(out);
}

inline std::wstring FixedAsciiField(const uint8_t* p, size_t maxLen) {
    size_t n = 0;
    while (n < maxLen && p[n] != 0) ++n;
    std::string tmp;
    tmp.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        uint8_t b = p[i];
        if (b >= 32 && b < 127) tmp.push_back(static_cast<char>(b));
        else if (b >= 128) tmp.push_back('?');
    }
    return PathUtils::Trim(PathUtils::Utf8ToWide(tmp));
}

inline std::wstring Utf16BytesToWide(const uint8_t* p, size_t len, bool bigEndian) {
    std::wstring out;
    out.reserve(len / 2);
    for (size_t i = 0; i + 2 <= len; i += 2) {
        uint16_t u = bigEndian ? DetailBinarySysDoc::RdU16BE(p + i) : DetailBinarySysDoc::RdU16LE(p + i);
        if (u == 0) break;
        if (u == 0xFEFF || u == 0xFFFE) continue;
        out.push_back(static_cast<wchar_t>(u));
    }
    return PathUtils::Trim(out);
}

} // namespace DetailMediaAndScoreDoc
} // namespace Formats
