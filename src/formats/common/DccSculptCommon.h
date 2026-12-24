#pragma once
// DccSculptCommon.h — Coordinate checks, Modo indices and zlib streams of the sculpting and DCC readers
// Part of MeshFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailDccSculpt {

using ::Explorer2::ByteIO::RdU16LE;
using ::Explorer2::ByteIO::RdU32LE;
using ::Explorer2::ByteIO::RdU64LE;
using ::Explorer2::ByteIO::RdF32LE;
using ::Explorer2::ByteIO::RdU16BE;
using ::Explorer2::ByteIO::RdU32BE;
using ::Explorer2::ByteIO::RdU64BE;
using ::Explorer2::ByteIO::RdF32BE;
using ::Explorer2::ByteIO::RdF64BE;

inline bool IsValidCoord3(float x, float y, float z) {
    return std::isfinite(x) && std::isfinite(y) && std::isfinite(z) &&
           std::fabs(x) < 1e8f && std::fabs(y) < 1e8f && std::fabs(z) < 1e8f;
}

// Read Modo / LWO2 variable-length big-endian index (VX):
//   if byte[0] != 0xFF -> 2-byte uint16BE (0 .. 65279)
//   if byte[0] == 0xFF -> 4-byte uint32BE & 0x00FFFFFF (0 .. 16777215)
inline bool ReadModoVx(const uint8_t* data, size_t endPos, size_t& pos, uint32_t& outIdx) {
    if (pos + 2 > endPos) return false;
    if (data[pos] != 0xFFu) {
        outIdx = RdU16BE(data + pos);
        pos += 2;
        return true;
    }
    if (pos + 4 > endPos) return false;
    outIdx = RdU32BE(data + pos) & 0x00FFFFFFu;
    pos += 4;
    return true;
}

inline bool TryFindAndInflateZlib(const uint8_t* data, size_t size, size_t maxScanOff, std::vector<uint8_t>& out) {
    out.clear();
    if (!data || size < 8) return false;
    size_t limit = std::min(size - 6, maxScanOff);
    for (size_t off = 0; off <= limit; ++off) {
        uint8_t b0 = data[off];
        uint8_t b1 = data[off + 1];
        if (b0 == 0x78u && (b1 == 0x01u || b1 == 0x5Eu || b1 == 0x9Cu || b1 == 0xDAu)) {
            if ((((static_cast<uint16_t>(b0) << 8) | b1) % 31u) == 0u) {
                std::vector<uint8_t> tmp;
                if (ZipDeflate::InflateZlib(data + off, size - off, tmp, 128 * 1024 * 1024) && tmp.size() >= 16) {
                    out = std::move(tmp);
                    return true;
                }
            }
        }
    }
    return false;
}


} // namespace DetailDccSculpt

} // namespace Formats
