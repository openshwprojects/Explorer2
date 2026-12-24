#pragma once
// AudioHeaderCommon.h — Byte order, 80-bit floats, durations and FourCCs for the audio file inspectors
// Part of DocFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailAudio {

inline uint32_t Le32(const uint8_t* p) { return ::Explorer2::ByteIO::RdU32LE(p); }
inline uint16_t Le16(const uint8_t* p) { return ::Explorer2::ByteIO::RdU16LE(p); }
inline uint32_t Be32(const uint8_t* p) { return ::Explorer2::ByteIO::RdU32BE(p); }
inline uint16_t Be16(const uint8_t* p) { return ::Explorer2::ByteIO::RdU16BE(p); }

// IEEE 754 80-bit extended (AIFF sample rate)
inline double Extended80(const uint8_t* p) {
    int exp = ((p[0] & 0x7F) << 8) | p[1];
    uint64_t mant = 0;
    for (int i = 0; i < 8; ++i) mant = (mant << 8) | p[2 + i];
    if (exp == 0 && mant == 0) return 0.0;
    double v = std::ldexp(static_cast<double>(mant), exp - 16383 - 63);
    return (p[0] & 0x80) ? -v : v;
}

inline std::wstring Duration(double seconds) {
    if (!(seconds >= 0.0) || !std::isfinite(seconds)) return L"";
    long long ms = static_cast<long long>(seconds * 1000.0 + 0.5);
    wchar_t buf[64];
    if (ms >= 3600000) swprintf_s(buf, L"%lld:%02lld:%02lld.%03lld", ms / 3600000, (ms / 60000) % 60, (ms / 1000) % 60, ms % 1000);
    else swprintf_s(buf, L"%lld:%02lld.%03lld", ms / 60000, (ms / 1000) % 60, ms % 1000);
    return buf;
}

inline std::wstring FourCC(const uint8_t* p) {
    std::wstring s;
    for (int i = 0; i < 4; ++i) s.push_back((p[i] >= 32 && p[i] < 127) ? static_cast<wchar_t>(p[i]) : L'?');
    return s;
}

inline std::wstring TextField(const uint8_t* p, size_t n) {
    std::string s(reinterpret_cast<const char*>(p), n);
    while (!s.empty() && (s.back() == '\0' || s.back() == ' ')) s.pop_back();
    return PathUtils::Utf8ToWide(s);
}

} // namespace DetailAudio

} // namespace Formats
