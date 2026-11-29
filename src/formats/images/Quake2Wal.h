#pragma once
// Quake2Wal.h — Quake II & Ion Storm Daikatana v3 Mipmapped Texture (.wal) Decoder
#include "../common/RetroQuakeCommon.h"

namespace Formats {

inline bool DecodeQuake2Wal(const uint8_t* data, size_t size, ExtendedImageInfo& outInfo) {
    if (!data || size < 100) return false;

    auto readPrintable32 = [](const uint8_t* p, std::string& outStr) -> bool {
        outStr.clear();
        for (size_t i = 0; i < 32u; ++i) {
            const uint8_t c = p[i];
            if (c == 0u) break;
            if (c < 0x20u || c > 0x7Eu) return false;
            outStr.push_back(static_cast<char>(c));
        }
        return true;
    };

    std::string texName;
    if (!readPrintable32(data, texName)) return false;

    const uint32_t field32 = RetroTexDetail::RdU32LE(data + 32);

    // Branch A: Ion Storm Daikatana v3 .wal (version == 3 at +32, embedded 768-byte RGB palette at +124..+891)
    if (field32 == 3u && size >= 892u) {
        const uint32_t w    = RetroTexDetail::RdU32LE(data + 36);
        const uint32_t h    = RetroTexDetail::RdU32LE(data + 40);
        const uint32_t off0 = RetroTexDetail::RdU32LE(data + 44);
        const uint32_t flags = RetroTexDetail::RdU32LE(data + 112);
        if (w == 0 || h == 0 || w > 4096u || h > 4096u || (w & 7u) != 0u || (h & 7u) != 0u) return false;
        const size_t mip0Bytes = static_cast<size_t>(w) * h;
        if (off0 < 892u || off0 > size || mip0Bytes > size - off0) return false;

        const uint8_t* palBytes = data + 124u;
        const bool hasKeyAlpha = (!texName.empty() && texName[0] == '{') || ((flags & 0x30u) != 0u);
        outInfo.width = w;
        outInfo.height = h;
        outInfo.origWidth = w;
        outInfo.origHeight = h;
        outInfo.channels = hasKeyAlpha ? 4u : 3u;
        outInfo.bitsPerChannel = 8u;
        outInfo.formatName = L"Daikatana WAL v3 Texture (.wal" +
            (texName.empty() ? std::wstring() : (L", " + PathUtils::Utf8ToWide(texName))) + L")";
        outInfo.bgraPixels.resize(mip0Bytes * 4u);

        const uint8_t* src = data + off0;
        for (size_t i = 0; i < mip0Bytes; ++i) {
            const uint8_t idx = src[i];
            const uint8_t a = (hasKeyAlpha && idx == 255u) ? 0u : 255u;
            WritePremulBGRA(&outInfo.bgraPixels[i * 4u],
                            palBytes[idx * 3u + 0u], palBytes[idx * 3u + 1u], palBytes[idx * 3u + 2u], a);
        }
        outInfo.valid = true;
        return true;
    }

    // Branch B: Standard Quake II 100-byte miptex_wal_t header + 4 mip offsets
    const uint32_t w     = field32;
    const uint32_t h     = RetroTexDetail::RdU32LE(data + 36);
    const uint32_t off0  = RetroTexDetail::RdU32LE(data + 40);
    const uint32_t off1  = RetroTexDetail::RdU32LE(data + 44);
    const uint32_t off2  = RetroTexDetail::RdU32LE(data + 48);
    const uint32_t off3  = RetroTexDetail::RdU32LE(data + 52);
    const uint32_t flags = RetroTexDetail::RdU32LE(data + 88);

    std::string animName;
    if (!readPrintable32(data + 56, animName)) return false;

    if (w == 0 || h == 0 || w > 4096u || h > 4096u || (w & 7u) != 0u || (h & 7u) != 0u) {
        return false;
    }
    const size_t mip0Bytes = static_cast<size_t>(w) * h;
    if (off0 < 100u || off0 > size || mip0Bytes > size - off0) return false;
    // 32-bit overflow-safe sub-mip offset checks
    if (off1 != 0u && (off1 < 100u || off1 > size || (mip0Bytes >> 2) > size - off1)) return false;
    if (off2 != 0u && (off2 < 100u || off2 > size || (mip0Bytes >> 4) > size - off2)) return false;
    if (off3 != 0u && (off3 < 100u || off3 > size || (mip0Bytes >> 6) > size - off3)) return false;

    uint8_t pal[256][3];
    RetroTexDetail::BuildQuakeDefaultPalette(pal, true);

    const bool hasKeyAlpha = (!texName.empty() && texName[0] == '{') || ((flags & 0x30u) != 0u);
    outInfo.width = w;
    outInfo.height = h;
    outInfo.origWidth = w;
    outInfo.origHeight = h;
    outInfo.channels = hasKeyAlpha ? 4u : 3u;
    outInfo.bitsPerChannel = 8u;
    std::wstring label = L"Quake II WAL Texture (.wal";
    if (!texName.empty()) label += L", " + PathUtils::Utf8ToWide(texName);
    if (!animName.empty()) label += L" -> " + PathUtils::Utf8ToWide(animName);
    label += L")";
    outInfo.formatName = std::move(label);
    outInfo.bgraPixels.resize(mip0Bytes * 4u);

    const uint8_t* src = data + off0;
    for (size_t i = 0; i < mip0Bytes; ++i) {
        const uint8_t idx = src[i];
        const uint8_t a = (hasKeyAlpha && idx == 255u) ? 0u : 255u;
        WritePremulBGRA(&outInfo.bgraPixels[i * 4u], pal[idx][0], pal[idx][1], pal[idx][2], a);
    }
    outInfo.valid = true;
    return true;
}

} // namespace Formats
