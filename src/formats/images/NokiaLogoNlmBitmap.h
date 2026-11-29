#pragma once
// NokiaLogoNlmBitmap.h — Nokia Logo Manager Operator / Caller / Startup Bitmap (.nlm — "NLM ") Decoder

namespace Formats {

inline bool DecodeNokiaLogoNlmBitmap(
    const uint8_t* data,
    size_t size,
    uint32_t maxDimension,
    ExtendedImageInfo& outInfo)
{
    // 10-byte NLM header: "NLM " (4B) + ver (1B == 0x01) + logoType (1B: 0..3) + planesMinus1 (1B: 0..7)
    //                   + width (1B) + height (1B) + marker (1B == 0x01)
    if (!data || size < 11u || std::memcmp(data, "NLM ", 4) != 0) return false;

    const uint8_t ver          = data[4u];
    const uint8_t logoType     = data[5u];
    const uint8_t planesMinus1 = data[6u];
    const uint8_t width        = data[7u];
    const uint8_t height       = data[8u];
    const uint8_t fixedOne     = data[9u];

    if (ver != 1u || logoType > 3u || planesMinus1 > 7u || width == 0u || height == 0u || fixedOne != 1u) {
        return false;
    }

    const size_t numPlanes = static_cast<size_t>(planesMinus1) + 1u;
    const size_t rowBytes  = (static_cast<size_t>(width) + 7u) / 8u;
    const size_t planeSz   = rowBytes * height;
    if (size < 10u + numPlanes * planeSz) return false;

    const uint8_t* bits = data + 10u;
    std::vector<uint8_t> bgra(static_cast<size_t>(width) * height * 4u, 0u);

    // Classic Nokia monochrome / multi-plane LCD rendering (0 = LCD lit background, max = dark ink)
    const uint32_t maxLevel = (numPlanes <= 2u) ? ((1u << numPlanes) - 1u) : static_cast<uint32_t>(numPlanes);
    for (uint32_t y = 0u; y < height; ++y) {
        for (uint32_t x = 0u; x < width; ++x) {
            const size_t byteOff = static_cast<size_t>(y) * rowBytes + (x >> 3);
            const uint8_t mask = static_cast<uint8_t>(0x80u >> (x & 7u));
            uint32_t level = 0u;
            if (numPlanes <= 2u) {
                for (size_t p = 0u; p < numPlanes; ++p) {
                    if ((bits[p * planeSz + byteOff] & mask) != 0u) level |= (1u << p);
                }
            } else {
                for (size_t p = 0u; p < numPlanes; ++p) {
                    if ((bits[p * planeSz + byteOff] & mask) != 0u) ++level;
                }
            }
            // Interpolate between backlit Nokia LCD light (#C7D6A5) and dark pixel (#1A2412)
            const float t = static_cast<float>(level) / static_cast<float>(maxLevel);
            const uint8_t r = static_cast<uint8_t>(std::lround(199.0f * (1.0f - t) + 26.0f * t));
            const uint8_t g = static_cast<uint8_t>(std::lround(214.0f * (1.0f - t) + 36.0f * t));
            const uint8_t b = static_cast<uint8_t>(std::lround(165.0f * (1.0f - t) + 18.0f * t));
            WritePremulBGRA(&bgra[(static_cast<size_t>(y) * width + x) * 4u], r, g, b, 255u);
        }
    }

    const wchar_t* kindStr = (logoType == 0u) ? L"Operator"
                           : (logoType == 1u) ? L"Caller Group"
                           : (logoType == 2u) ? L"Startup" : L"Picture";
    return ConsolePx::FinalizeConsoleImageInfo(
        outInfo, width, height, std::move(bgra),
        std::wstring(L"Nokia Logo Manager (") + kindStr + L" .nlm)",
        maxDimension);
}

} // namespace Formats
