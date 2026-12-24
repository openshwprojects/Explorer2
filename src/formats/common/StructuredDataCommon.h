#pragma once
// StructuredDataCommon.h — Hex, UTF-16, varints, base64 and printable-text checks for the structured data inspectors
// Part of DocFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailStructuredDataDoc {

using ::Explorer2::ByteIO::RdU16LE;
using ::Explorer2::ByteIO::RdU32LE;
using ::Explorer2::ByteIO::RdI32LE;
using ::Explorer2::ByteIO::RdU64LE;
using ::Explorer2::ByteIO::RdU16BE;
using ::Explorer2::ByteIO::RdU32BE;
using ::Explorer2::ByteIO::RdU64BE;

inline std::wstring HexBytes(const uint8_t* p, size_t n, size_t maxBytes = 16) { return PathUtils::HexBytes(p, n, L' ', maxBytes); }

inline std::wstring ReadUtf16LE(const uint8_t* p, size_t byteLen) {
    std::wstring out;
    size_t chars = byteLen / 2;
    out.reserve(chars);
    for (size_t i = 0; i < chars; ++i) {
        wchar_t wc = static_cast<wchar_t>(RdU16LE(p + i * 2));
        if (wc == 0) break;
        out.push_back(wc);
    }
    return out;
}

inline bool ReadVarint64(const uint8_t* data, size_t size, size_t& pos, uint64_t& outVal) { return ::Explorer2::ByteIO::RdLeb128(data, size, pos, outVal, 10); }

inline bool IsMostlyPrintableUtf8(const uint8_t* p, size_t n) {
    if (n == 0) return false;
    size_t good = 0;
    for (size_t i = 0; i < n; ++i) {
        uint8_t c = p[i];
        if (c == 0) return false;
        if ((c >= 32 && c <= 126) || c == '\t' || c == '\r' || c == '\n' || c >= 0x80) ++good;
    }
    return good * 10 >= n * 9;
}

inline std::vector<uint8_t> DecodeBase64Block(std::string_view in) {
    std::vector<uint8_t> out;
    ::Explorer2::Base64::Decode(in, out);
    return out;
}


inline std::wstring TrimNullAscii(const uint8_t* p, size_t maxLen) {
    size_t n = 0;
    while (n < maxLen && p[n] != 0) ++n;
    return PathUtils::Utf8ToWide(std::string_view(reinterpret_cast<const char*>(p), n));
}

} // namespace DetailStructuredDataDoc
} // namespace Formats
