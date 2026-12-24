#pragma once
// PngPureDecode.h — PNG decoded by Explorer2's own inflate, for pictures stored inside other formats
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailPngPure {

inline bool DecodePng(
    const uint8_t* data,
    size_t size,
    uint32_t& outW,
    uint32_t& outH,
    std::vector<uint8_t>& outStraightRgba,
    uint32_t* outOrigChannels = nullptr,
    uint32_t* outOrigBitDepth = nullptr)
{
    return GpuTex::DecodePng(data, size, outW, outH, outStraightRgba, outOrigChannels, outOrigBitDepth);
}

inline bool DecodePngToImageInfo(
    const uint8_t* data,
    size_t size,
    const std::wstring& fmtLabel,
    ExtendedImageInfo& outInfo)
{
    return GpuTex::DecodePngToImageInfo(data, size, fmtLabel, outInfo);
}

} // namespace DetailPngPure

} // namespace Formats
