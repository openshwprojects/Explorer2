#pragma once
// ZipThumbnail.h — The best thumbnail picture inside a ZIP-based document
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailVectorAndRawImg {

inline bool TryDecodeBestZipThumbnail(
    const uint8_t* data, size_t size,
    const std::wstring& label,
    ExtendedImageInfo& outInfo)
{
    std::vector<std::string> names;
    CollectAllZipEntryNames(data, size, names);
    if (names.empty()) return false;

    struct ScoredEntry {
        int score = 0;
        std::string origName;
    };
    std::vector<ScoredEntry> matches;

    for (const auto& orig : names) {
        std::string norm = orig;
        for (char& ch : norm) {
            if (ch == '\\') ch = '/';
            else if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + ('a' - 'A'));
        }
        while (!norm.empty() && norm[0] == '/') norm.erase(norm.begin());

        auto endsWith = [&](std::string_view sfx) -> bool {
            return norm.size() >= sfx.size() && norm.compare(norm.size() - sfx.size(), sfx.size(), sfx) == 0;
        };
        bool isImgExt = endsWith(".png") || endsWith(".bmp") || endsWith(".jpg") ||
                        endsWith(".jpeg") || endsWith(".tif") || endsWith(".tiff");
        if (!isImgExt) continue;

        int score = 10;
        if (norm == "metadata/thumbnails/thumbnail.bmp")      score = 100;
        else if (norm == "previews/thumbnail.png")            score = 99;
        else if (norm == "previews/page1.png")                score = 98;
        else if (norm == "metadata/thumbnails/thumbnail.png") score = 97;
        else if (norm == "thumbnail.png" || norm == "preview.png" || norm == "thumbnail.bmp") score = 95;
        else if (norm.find("previews/") != std::string::npos || norm.find("thumbnails/") != std::string::npos) score = 90;
        else if (norm.find("thumb") != std::string::npos || norm.find("preview") != std::string::npos) score = 80;
        matches.push_back({ score, orig });
    }

    std::sort(matches.begin(), matches.end(), [](const ScoredEntry& a, const ScoredEntry& b) {
        return a.score > b.score;
    });

    for (const auto& m : matches) {
        std::vector<uint8_t> thumb;
        if (ZipDeflate::ExtractZipEntryFromMemory(data, size, m.origName.c_str(), thumb) && !thumb.empty()) {
            if (DetailLayeredAndHdrImg::DecodeEmbeddedWicBuffer(thumb.data(), thumb.size(), label, outInfo) && outInfo.valid) {
                return true;
            }
            if (thumb.size() > 54 && thumb[0] == 'B' && thumb[1] == 'M') {
                if (DecodeDibBufferToInfo(thumb.data() + 14, thumb.size() - 14, label, outInfo)) return true;
            } else if (DecodeDibBufferToInfo(thumb.data(), thumb.size(), label, outInfo)) {
                return true;
            }
        }
    }
    return false;
}

} // namespace DetailVectorAndRawImg
} // namespace Formats
