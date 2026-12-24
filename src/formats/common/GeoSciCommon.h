#pragma once
// GeoSciCommon.h — GRIB and IBM floats, coordinates, UTC times and column sizing of the geo and science readers
// Part of DocFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace GeoSciDetail {

using ::Explorer2::ByteIO::RdU16LE;
using ::Explorer2::ByteIO::RdU16BE;
using ::Explorer2::ByteIO::RdI16LE;
using ::Explorer2::ByteIO::RdI16BE;
using ::Explorer2::ByteIO::RdU24BE;
using ::Explorer2::ByteIO::RdU32LE;
using ::Explorer2::ByteIO::RdU32BE;
using ::Explorer2::ByteIO::RdI32LE;
using ::Explorer2::ByteIO::RdI32BE;
using ::Explorer2::ByteIO::RdU64LE;
using ::Explorer2::ByteIO::RdU64BE;
using ::Explorer2::ByteIO::RdI64LE;
using ::Explorer2::ByteIO::RdI64BE;
using ::Explorer2::ByteIO::RdF32LE;
using ::Explorer2::ByteIO::RdF32BE;
using ::Explorer2::ByteIO::RdF64LE;
using ::Explorer2::ByteIO::RdF64BE;

// WMO GRIB sign-magnitude integer decoders (MSB = sign bit, remaining bits = magnitude)
inline int16_t RdGribSignMag16(const uint8_t* p) {
    uint16_t u = RdU16BE(p);
    int16_t mag = static_cast<int16_t>(u & 0x7FFFu);
    return (u & 0x8000u) ? static_cast<int16_t>(-mag) : mag;
}
inline int32_t RdGribSignMag32(const uint8_t* p) {
    uint32_t u = RdU32BE(p);
    int32_t mag = static_cast<int32_t>(u & 0x7FFFFFFFu);
    return (u & 0x80000000u) ? -mag : mag;
}

// IBM System/360 32-bit hexadecimal floating-point (used by GRIB1 BDS reference value)
inline double RdIbmFloat32(const uint8_t* p) {
    uint32_t u = RdU32BE(p);
    if ((u & 0x7FFFFFFFu) == 0) return 0.0;
    double sign = (u & 0x80000000u) ? -1.0 : 1.0;
    int exp16 = static_cast<int>((u >> 24) & 0x7Fu) - 64;
    uint32_t mant = u & 0x00FFFFFFu;
    return sign * static_cast<double>(mant) * std::ldexp(1.0, 4 * exp16 - 24);
}

inline std::wstring FmtNum(double v, int prec = 6) {
    if (std::isnan(v)) return L"NaN";
    if (std::isinf(v)) return v < 0 ? L"-Inf" : L"Inf";
    wchar_t buf[64] = {};
    swprintf_s(buf, L"%.*g", prec, v);
    return buf;
}

inline std::wstring FmtCoord(double v) {
    if (!std::isfinite(v)) return L"0";
    wchar_t buf[64] = {};
    if (std::fabs(v) >= 1e12) swprintf_s(buf, L"%.6g", v);
    else swprintf_s(buf, L"%.6f", v);
    return buf;
}

inline std::wstring FormatUtcEpoch(int64_t unixSec) {
    return ::Explorer2::ReaderText::FormatUnixUtc(unixSec);
}

inline void FinalizeCols(SpreadsheetSheet& sh) {
    size_t mc = 0;
    for (const auto& r : sh.rows) mc = std::max(mc, r.size());
    sh.maxCols = mc;
}


} // namespace GeoSciDetail

} // namespace Formats
