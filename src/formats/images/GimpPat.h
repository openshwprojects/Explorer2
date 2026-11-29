#pragma once
// GimpPat.h — GIMP ('GPAT') Seamless Pattern Decoder (.pat)

namespace Formats {

inline bool DecodeGimpPat(const uint8_t* data, size_t size, ExtendedImageInfo& outInfo) {
    if (!data || size < 24 || std::memcmp(data + 20, "GPAT", 4) != 0) return false;

    const uint32_t hdrSize = ByteIO::RdU32BE(data + 0);
    const uint32_t version = ByteIO::RdU32BE(data + 4);
    const uint32_t pw      = ByteIO::RdU32BE(data + 8);
    const uint32_t ph      = ByteIO::RdU32BE(data + 12);
    const uint32_t bpp     = ByteIO::RdU32BE(data + 16);

    if (version != 1u || pw == 0 || ph == 0 || pw > 4096u || ph > 4096u || bpp < 1u || bpp > 4u) return false;
    if (hdrSize < 24u || hdrSize > 4096u || hdrSize > size) return false;

    const uint64_t payloadBytes = static_cast<uint64_t>(pw) * ph * bpp;
    if (payloadBytes > size - hdrSize) return false; // 32-bit overflow-safe

    std::string patName;
    for (size_t i = 24u; i < hdrSize && data[i] != 0u; ++i) {
        if (data[i] >= 0x20u) patName.push_back(static_cast<char>(data[i]));
    }

    // Tile 2x2 so seamless pattern tiling is immediately visible
    const uint32_t tileX = (pw <= 256u) ? 2u : 1u;
    const uint32_t tileY = (ph <= 256u) ? 2u : 1u;
    const uint32_t outW = pw * tileX, outH = ph * tileY;
    outInfo.width = outW; outInfo.height = outH;
    outInfo.origWidth = pw; outInfo.origHeight = ph;
    outInfo.channels = bpp; outInfo.bitsPerChannel = 8;
    outInfo.formatName = patName.empty()
        ? L"GIMP Seamless Pattern (.pat)"
        : (L"GIMP Seamless Pattern (.pat \u2014 " + PathUtils::Utf8ToWide(patName) + L")");
    outInfo.bgraPixels.resize(static_cast<size_t>(outW) * outH * 4u);

    const uint8_t* src = data + hdrSize;
    for (uint32_t y = 0; y < outH; ++y) {
        const uint32_t sy = y % ph;
        for (uint32_t x = 0; x < outW; ++x) {
            const uint32_t sx = x % pw;
            const uint8_t* p = src + (static_cast<size_t>(sy) * pw + sx) * bpp;
            uint8_t r = 0, g = 0, b = 0, a = 255u;
            if (bpp == 1u) { r = g = b = p[0]; }
            else if (bpp == 2u) { r = g = b = p[0]; a = p[1]; }
            else if (bpp == 3u) { r = p[0]; g = p[1]; b = p[2]; }
            else { r = p[0]; g = p[1]; b = p[2]; a = p[3]; }
            WritePremulBGRA(&outInfo.bgraPixels[(static_cast<size_t>(y) * outW + x) * 4u], r, g, b, a);
        }
    }
    outInfo.valid = true;
    return true;
}

} // namespace Formats
