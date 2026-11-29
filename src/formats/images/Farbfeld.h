#pragma once
// Farbfeld.h — suckless Farbfeld 16-bit Big-Endian RGBA (.ff / .farbfeld) Decoder

namespace Formats {

inline bool DecodeFarbfeld(const uint8_t* data, size_t size, ExtendedImageInfo& outInfo) {
    if (!data || size < 24 || std::memcmp(data, "farbfeld", 8) != 0) return false;

    const uint32_t w = ByteIO::RdU32BE(data + 8);
    const uint32_t h = ByteIO::RdU32BE(data + 12);
    if (w == 0 || h == 0 || w > kMaxRasterDimension || h > kMaxRasterDimension) return false;

    const uint64_t totalPixels64 = static_cast<uint64_t>(w) * h;
    if (totalPixels64 > 64ULL * 1024ULL * 1024ULL) return false;
    const uint64_t payloadBytes = totalPixels64 * 8ULL;
    if (payloadBytes > size - 16u) return false;

    const size_t totalPixels = static_cast<size_t>(totalPixels64);
    outInfo.width = w;
    outInfo.height = h;
    outInfo.origWidth = w;
    outInfo.origHeight = h;
    outInfo.channels = 4;
    outInfo.bitsPerChannel = 16;
    outInfo.formatName = L"Farbfeld 16-bit RGBA (.ff)";
    outInfo.bgraPixels.resize(totalPixels * 4u);

    const uint8_t* src = data + 16;
    for (size_t i = 0; i < totalPixels; ++i) {
        const uint32_t r16 = ByteIO::RdU16BE(src + i * 8u + 0u);
        const uint32_t g16 = ByteIO::RdU16BE(src + i * 8u + 2u);
        const uint32_t b16 = ByteIO::RdU16BE(src + i * 8u + 4u);
        const uint32_t a16 = ByteIO::RdU16BE(src + i * 8u + 6u);
        const uint8_t r = static_cast<uint8_t>((r16 + 128u) / 257u);
        const uint8_t g = static_cast<uint8_t>((g16 + 128u) / 257u);
        const uint8_t b = static_cast<uint8_t>((b16 + 128u) / 257u);
        const uint8_t a = static_cast<uint8_t>((a16 + 128u) / 257u);
        WritePremulBGRA(&outInfo.bgraPixels[i * 4u], r, g, b, a);
    }
    outInfo.valid = true;
    return true;
}

} // namespace Formats
