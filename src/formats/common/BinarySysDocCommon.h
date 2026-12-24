#pragma once
// BinarySysDocCommon.h — Bounded reads and hex, GUID and time formatting for the system and binary file inspectors
// Part of DocFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailBinarySysDoc {

using ::Explorer2::ByteIO::RdU16LE;
using ::Explorer2::ByteIO::RdU32LE;
using ::Explorer2::ByteIO::RdI32LE;
using ::Explorer2::ByteIO::RdU64LE;
using ::Explorer2::ByteIO::RdU16BE;
using ::Explorer2::ByteIO::RdU32BE;
using ::Explorer2::ByteIO::RdU64BE;

inline bool ReadSourceExact(SourceBytes& src, uint64_t off, uint8_t* dst, size_t len) {
    std::vector<uint8_t> tmp;
    const uint8_t* p = src.Read(off, len, tmp);
    if (!p) return false;
    if (len > 0) std::memcpy(dst, p, len);
    return true;
}

inline bool ReadSourceVec(SourceBytes& src, uint64_t off, size_t len, std::vector<uint8_t>& outVec) {
    outVec.clear();
    if (len == 0) return true;
    std::vector<uint8_t> tmp;
    const uint8_t* p = src.Read(off, len, tmp);
    if (!p) return false;
    if (!tmp.empty() && p == tmp.data()) outVec = std::move(tmp);
    else outVec.assign(p, p + len);
    return true;
}

inline std::wstring Hex32(uint32_t v) {
    wchar_t buf[32] = {};
    swprintf_s(buf, L"0x%08X", v);
    return buf;
}
inline std::wstring Hex64(uint64_t v) {
    wchar_t buf[32] = {};
    swprintf_s(buf, L"0x%016llX", static_cast<unsigned long long>(v));
    return buf;
}

inline std::wstring HexBytes(const uint8_t* p, size_t len, wchar_t sep = 0) { return PathUtils::HexBytes(p, len, sep); }

inline std::wstring FormatFileTimeUtc(uint64_t ftVal) {
    if (ftVal == 0 || ftVal >= 0x7FFFFFFFFFFFFFFFULL) return L"(not set)";
    FILETIME ft = {};
    ft.dwLowDateTime  = static_cast<DWORD>(ftVal & 0xFFFFFFFFu);
    ft.dwHighDateTime = static_cast<DWORD>(ftVal >> 32);
    SYSTEMTIME st = {};
    if (!FileTimeToSystemTime(&ft, &st) || st.wYear < 1970 || st.wYear > 2200) return L"(invalid)";
    wchar_t buf[64] = {};
    swprintf_s(buf, L"%04u-%02u-%02u %02u:%02u:%02u.%03u UTC",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    return buf;
}

inline std::wstring FormatUnixTimeUtc(uint32_t unixSec) {
    if (unixSec == 0) return L"0 (not set)";
    const uint64_t ftVal = (static_cast<uint64_t>(unixSec) + 11644473600ULL) * 10000000ULL;
    return FormatFileTimeUtc(ftVal) + L" (" + std::to_wstring(unixSec) + L")";
}

inline std::wstring FormatGuidLE(const uint8_t* g) {
    wchar_t buf[64] = {};
    swprintf_s(buf, L"{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
        RdU32LE(g), RdU16LE(g + 4), RdU16LE(g + 6),
        g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]);
    return buf;
}

inline std::wstring ReadUtf16LEBounded(const uint8_t* p, size_t maxBytes, bool stopAtNul = true) {
    std::wstring out;
    const size_t nChars = maxBytes / 2;
    out.reserve(std::min<size_t>(nChars, 512));
    for (size_t i = 0; i < nChars; ++i) {
        const wchar_t wc = static_cast<wchar_t>(RdU16LE(p + i * 2));
        if (wc == 0 && stopAtNul) break;
        if (wc >= 0x20 || wc == L'\t') out.push_back(wc);
    }
    return out;
}

inline std::string ReadCStrBounded(const std::vector<uint8_t>& raw, size_t off, size_t maxLen = 512) {
    if (off >= raw.size()) return {};
    const size_t lim = std::min<size_t>(raw.size() - off, maxLen);
    size_t n = 0;
    while (n < lim && raw[off + n] != 0) ++n;
    return std::string(reinterpret_cast<const char*>(raw.data() + off), n);
}

} // namespace DetailBinarySysDoc

} // namespace Formats
