#pragma once
// ZipArtworkCommon.h — XML attributes, blend names and the merged picture of ZIP-based artwork (OpenRaster, Krita)
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailArtFont {

inline std::string_view TrimAsciiView(std::string_view sv) { return ::Explorer2::PathUtils::TrimAscii(sv); }

inline std::string GetXmlAttr(std::string_view tag, std::string_view attrName) {
    std::string_view v;
    return ::Explorer2::XmlTagScan::FindAttr(tag, attrName, v, false) ? std::string(v) : std::string();
}

inline int ParseIntOr(const std::string& s, int defVal) {
    if (s.empty()) return defVal;
    char* endP = nullptr;
    long v = std::strtol(s.c_str(), &endP, 10);
    return (endP != s.c_str()) ? static_cast<int>(v) : defVal;
}

inline float ParseFloatOr(const std::string& s, float defVal) {
    if (s.empty()) return defVal;
    char* endP = nullptr;
    float v = std::strtof(s.c_str(), &endP);
    return (endP != s.c_str() && std::isfinite(v)) ? v : defVal;
}

using DetailLayeredAndHdrImg::LayerBlendOp;
using DetailLayeredAndHdrImg::BlendPremulBgraPixel;

inline LayerBlendOp ParseBlendOp(std::string_view op) {
    if (op.find("multiply") != std::string_view::npos)   return LayerBlendOp::Multiply;
    if (op.find("screen") != std::string_view::npos)     return LayerBlendOp::Screen;
    if (op.find("plus") != std::string_view::npos || op.find("add") != std::string_view::npos) return LayerBlendOp::Plus;
    if (op.find("lighten") != std::string_view::npos)    return LayerBlendOp::Lighten;
    if (op.find("darken") != std::string_view::npos)     return LayerBlendOp::Darken;
    if (op.find("overlay") != std::string_view::npos)    return LayerBlendOp::Overlay;
    if (op.find("hard-light") != std::string_view::npos) return LayerBlendOp::HardLight;
    if (op.find("soft-light") != std::string_view::npos) return LayerBlendOp::SoftLight;
    if (op.find("color-dodge") != std::string_view::npos) return LayerBlendOp::ColorDodge;
    if (op.find("color-burn") != std::string_view::npos) return LayerBlendOp::ColorBurn;
    if (op.find("difference") != std::string_view::npos) return LayerBlendOp::Difference;
    if (op.find("exclusion") != std::string_view::npos)  return LayerBlendOp::Exclusion;
    return LayerBlendOp::SrcOver;
}

inline const ZipDeflate::ArchiveItemMeta* FindZipEntryCaseInsensitive(
    const std::vector<ZipDeflate::ArchiveItemMeta>& entries,
    std::wstring relPath)
{
    for (wchar_t& ch : relPath) if (ch == L'\\') ch = L'/';
    while (!relPath.empty() && relPath.front() == L'/') relPath.erase(relPath.begin());
    std::wstring targetLower = PathUtils::ToLower(relPath);
    for (const auto& e : entries) {
        std::wstring nl = PathUtils::ToLower(e.pathInArchive);
        for (wchar_t& ch : nl) if (ch == L'\\') ch = L'/';
        while (!nl.empty() && nl.front() == L'/') nl.erase(nl.begin());
        if (nl == targetLower) return &e;
    }
    return nullptr;
}

inline bool DecodeZipArtworkFallback(
    const uint8_t* data, size_t size,
    const std::vector<ZipDeflate::ArchiveItemMeta>& entries,
    const std::wstring& label,
    ExtendedImageInfo& outInfo)
{
    // 2. Fallback: extract layer names if not yet populated & decode mergedimage.png / preview PNG
    if (outInfo.layerNames.empty()) {
        for (const auto& e : entries) {
            std::wstring nl = PathUtils::ToLower(e.pathInArchive);
            if (nl == L"stack.xml" || nl == L"maindoc.xml") {
                std::vector<uint8_t> xmlBytes;
                if (ZipDeflate::ExtractZipEntryFromMemory(data, size, e, xmlBytes) && !xmlBytes.empty()) {
                    std::string_view sv(reinterpret_cast<const char*>(xmlBytes.data()), xmlBytes.size());
                    size_t pos = 0;
                    while ((pos = sv.find("name=\"", pos)) != std::string_view::npos && outInfo.layerNames.size() < 32) {
                        pos += 6;
                        size_t endQ = sv.find('"', pos);
                        if (endQ == std::string_view::npos) break;
                        outInfo.layerNames.push_back(PathUtils::Utf8ToWide(sv.substr(pos, endQ - pos)));
                        pos = endQ + 1;
                    }
                }
            }
        }
    }

    // The full-size flattened image first, then the previews, whatever their order in the archive: mergedimage.png,
    // preview.png, the thumbnails, else any PNG
    const ZipDeflate::ArchiveItemMeta* bestPng = nullptr;
    int bestRank = 99;
    for (const auto& e : entries) {
        std::wstring nl = PathUtils::ToLower(e.pathInArchive);
        int rank = 99;
        if (nl == L"mergedimage.png") rank = 0;
        else if (nl == L"preview.png") rank = 1;
        else if (nl == L"thumbnails/thumbnail.png" || nl == L"quicklook/thumbnail.png") rank = 2;
        else if (nl.size() > 4 && nl.substr(nl.size() - 4) == L".png") rank = 3;
        if (rank < bestRank) {
            bestRank = rank;
            bestPng = &e;
        }
    }
    if (bestPng) {
        std::vector<uint8_t> pngBytes;
        if (ZipDeflate::ExtractZipEntryFromMemory(data, size, *bestPng, pngBytes) && !pngBytes.empty()) {
            std::vector<std::wstring> savedLayers = std::move(outInfo.layerNames);
            if (DetailLayeredAndHdrImg::DecodeEmbeddedWicBuffer(pngBytes.data(), pngBytes.size(), label, outInfo)) {
                if (outInfo.layerNames.empty()) outInfo.layerNames = std::move(savedLayers);
                return true;
            }
        }
    }
    return false;
}

} // namespace DetailArtFont

} // namespace Formats
