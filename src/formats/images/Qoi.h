#pragma once
// ============================================================================
// 7. QUITE OK IMAGE (.qoi) — Full Specification Decoder
// ============================================================================
bool DecodeQOI(const uint8_t* data, size_t size, ExtendedImageInfo& outInfo) {
    if (!data || size < 23 || std::memcmp(data, "qoif", 4) != 0) return false;

    const uint32_t width      = ReadU32BE(data + 4);
    const uint32_t height     = ReadU32BE(data + 8);
    const uint8_t  channels   = data[12];
    const uint8_t  colorspace = data[13];
    if (width == 0 || height == 0 || width > kMaxRasterDimension || height > kMaxRasterDimension) return false;
    if (channels != 3u && channels != 4u) return false;
    if (colorspace > 1u) return false; // 0 = sRGB with linear alpha, 1 = all channels linear

    const uint64_t totalPixels64 = static_cast<uint64_t>(width) * height;
    if (totalPixels64 > 64ULL * 1024ULL * 1024ULL) return false;

    // Verify QOI 8-byte end-of-stream marker (00 00 00 00 00 00 00 01)
    static constexpr uint8_t kQoiEndMarker[8] = { 0, 0, 0, 0, 0, 0, 0, 1 };
    if (std::memcmp(data + size - 8u, kQoiEndMarker, 8u) != 0) return false;

    const size_t totalPixels = static_cast<size_t>(totalPixels64);
    outInfo.width = width;
    outInfo.height = height;
    outInfo.origWidth = width;
    outInfo.origHeight = height;
    outInfo.channels = channels;
    outInfo.bitsPerChannel = 8;
    outInfo.formatName = L"Quite OK Image (QOI)";
    outInfo.bgraPixels.resize(totalPixels * 4u);

    struct QoiPx { uint8_t r = 0, g = 0, b = 0, a = 0; };
    QoiPx index[64] = {};
    QoiPx px = { 0, 0, 0, 255 };

    size_t pos = 14u;
    const size_t endPos = size - 8u;
    uint32_t run = 0;

    for (size_t i = 0; i < totalPixels; ++i) {
        if (run > 0u) {
            --run;
        } else {
            if (pos >= endPos) return false; // Truncated QOI opcode stream
            const uint8_t b1 = data[pos++];
            if (b1 == 0xFEu) { // QOI_OP_RGB
                if (endPos - pos < 3u) return false;
                px.r = data[pos++];
                px.g = data[pos++];
                px.b = data[pos++];
            } else if (b1 == 0xFFu) { // QOI_OP_RGBA
                if (endPos - pos < 4u) return false;
                px.r = data[pos++];
                px.g = data[pos++];
                px.b = data[pos++];
                px.a = data[pos++];
            } else if ((b1 & 0xC0u) == 0x00u) { // QOI_OP_INDEX
                px = index[b1 & 0x3Fu];
            } else if ((b1 & 0xC0u) == 0x40u) { // QOI_OP_DIFF
                px.r = static_cast<uint8_t>(px.r + ((b1 >> 4) & 0x03u) - 2u);
                px.g = static_cast<uint8_t>(px.g + ((b1 >> 2) & 0x03u) - 2u);
                px.b = static_cast<uint8_t>(px.b + (b1 & 0x03u) - 2u);
            } else if ((b1 & 0xC0u) == 0x80u) { // QOI_OP_LUMA
                if (pos >= endPos) return false;
                const uint8_t b2 = data[pos++];
                const int vg = static_cast<int>(b1 & 0x3Fu) - 32;
                px.r = static_cast<uint8_t>(px.r + vg - 8 + static_cast<int>((b2 >> 4) & 0x0Fu));
                px.g = static_cast<uint8_t>(px.g + vg);
                px.b = static_cast<uint8_t>(px.b + vg - 8 + static_cast<int>(b2 & 0x0Fu));
            } else { // QOI_OP_RUN
                run = (b1 & 0x3Fu);
            }
            const uint32_t hash = (static_cast<uint32_t>(px.r) * 3u +
                                   static_cast<uint32_t>(px.g) * 5u +
                                   static_cast<uint32_t>(px.b) * 7u +
                                   static_cast<uint32_t>(px.a) * 11u) & 63u;
            index[hash] = px;
        }
        WritePremulBGRA(&outInfo.bgraPixels[i * 4u], px.r, px.g, px.b, px.a);
    }

    outInfo.valid = true;
    return true;
}
