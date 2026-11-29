#pragma once
// Wbmp.h — OMA / WAP-190 Wireless Application Protocol Bitmap (.wbmp) Type 0 Decoder

namespace Formats {

inline bool DecodeWBMP(const uint8_t* data, size_t size, ExtendedImageInfo& outInfo) {
    if (!data || size < 5 || data[0] != 0) return false; // TypeField must be 0 (uncompressed B/W bitmap)

    const uint8_t fixHdr = data[1];
    // Reserved low bits (bits 0..4) in FixHeaderField must be 0 per WAP-190
    if ((fixHdr & 0x1Fu) != 0u) return false;

    size_t pos = 2;
    auto readUintVar = [&](uint32_t& outVal) -> bool {
        outVal = 0;
        for (int i = 0; i < 5; ++i) {
            if (pos >= size) return false;
            const uint8_t b = data[pos++];
            if (i == 4 && (outVal >> 25) != 0u) return false; // uint32 overflow
            outVal = (outVal << 7) | static_cast<uint32_t>(b & 0x7Fu);
            if ((b & 0x80u) == 0u) return true;
        }
        return false; // Unterminated >5-byte varint
    };

    // Optional WAP-190 Extension Headers when bit 7 of FixHeaderField is set
    if ((fixHdr & 0x80u) != 0u) {
        const uint8_t extType = static_cast<uint8_t>((fixHdr >> 5) & 0x03u);
        if (extType == 0u) {
            // Type 00: sequence of single-byte bitfield extension headers (bit 7 = more headers follow)
            for (int guard = 0; guard < 64; ++guard) {
                if (pos >= size) return false;
                const uint8_t extB = data[pos++];
                if ((extB & 0x80u) == 0u) break;
                if (guard == 63) return false;
            }
        } else if (extType == 3u) {
            // Type 11: sequence of parameter/value identifier extension headers
            for (int guard = 0; guard < 64; ++guard) {
                if (pos >= size) return false;
                const uint8_t hdrB = data[pos++];
                const size_t paramLen = static_cast<size_t>((hdrB >> 4) & 0x07u) + 1u;
                const size_t valLen   = static_cast<size_t>(hdrB & 0x0Fu) + 1u;
                if (paramLen + valLen > size - pos) return false;
                pos += paramLen + valLen;
                if ((hdrB & 0x80u) == 0u) break;
                if (guard == 63) return false;
            }
        } else {
            return false; // Reserved extension types 01 / 10
        }
    }

    uint32_t w = 0, h = 0;
    if (!readUintVar(w) || !readUintVar(h)) return false;
    if (w == 0 || h == 0 || w > 8192u || h > 8192u) return false;

    const size_t rowBytes = (static_cast<size_t>(w) + 7u) / 8u;
    const uint64_t totalDataBytes = static_cast<uint64_t>(rowBytes) * h;
    if (totalDataBytes > size - pos) return false;
    // Reject large trailing garbage so arbitrary binary files starting with 00 00 01 01 do not false-match
    if (size - pos - static_cast<size_t>(totalDataBytes) > 64u) return false;

    outInfo.width = w;
    outInfo.height = h;
    outInfo.origWidth = w;
    outInfo.origHeight = h;
    outInfo.channels = 1;
    outInfo.bitsPerChannel = 1;
    outInfo.formatName = L"WAP Wireless Bitmap (.wbmp)";
    outInfo.bgraPixels.resize(static_cast<size_t>(w) * h * 4u);

    const uint8_t* src = data + pos;
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* row = src + static_cast<size_t>(y) * rowBytes;
        for (uint32_t x = 0; x < w; ++x) {
            const bool white = ((row[x >> 3] >> (7u - (x & 7u))) & 1u) != 0u;
            const uint8_t c = white ? 255u : 0u;
            uint8_t* dst = &outInfo.bgraPixels[(static_cast<size_t>(y) * w + x) * 4u];
            dst[0] = c; dst[1] = c; dst[2] = c; dst[3] = 255u;
        }
    }
    outInfo.valid = true;
    return true;
}

} // namespace Formats
