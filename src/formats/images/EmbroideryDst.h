#pragma once
// EmbroideryDst.h — Tajima Industrial Embroidery Stitch Renderer (.dst)

namespace Formats {

inline bool DecodeEmbroideryDst(const uint8_t* data, size_t size, ExtendedImageInfo& outInfo) {
    if (!data || size < 515) return false;
    // Tajima DST 512-byte ASCII header starts with "LA:" (or printable field labels)
    if (std::memcmp(data, "LA:", 3) != 0 && std::memcmp(data, "la:", 3) != 0) {
        bool hasColonLabel = false;
        for (size_t i = 0; i + 3 < 64; ++i) {
            if (data[i] >= 'A' && data[i] <= 'Z' && data[i + 1] >= 'A' && data[i + 1] <= 'Z' && data[i + 2] == ':') {
                hasColonLabel = true;
                break;
            }
        }
        if (!hasColonLabel) return false;
    }

    // Extract Tajima LA: design label from 512-byte header
    std::string designTitle;
    const std::string_view hdrSv(reinterpret_cast<const char*>(data), 512u);
    size_t laPos = hdrSv.find("LA:");
    if (laPos == std::string_view::npos) laPos = hdrSv.find("la:");
    if (laPos != std::string_view::npos) {
        laPos += 3u;
        size_t laEnd = laPos;
        while (laEnd < 512u && laEnd < laPos + 20u &&
               hdrSv[laEnd] != '\r' && hdrSv[laEnd] != '\n' && hdrSv[laEnd] != '\x1A' && hdrSv[laEnd] != '\0')
        {
            const unsigned char ch = static_cast<unsigned char>(hdrSv[laEnd]);
            if (ch >= 0x20u && ch <= 0x7Eu) designTitle.push_back(static_cast<char>(ch));
            ++laEnd;
        }
        while (!designTitle.empty() && designTitle.back() == ' ') designTitle.pop_back();
        while (!designTitle.empty() && designTitle.front() == ' ') designTitle.erase(designTitle.begin());
    }

    std::vector<DetailVectorAndRawImg::StitchPt> pts;
    std::wstring label = L"Tajima Embroidery Stitch Design (.dst";
    if (!designTitle.empty()) label += L" \u2014 " + PathUtils::Utf8ToWide(designTitle);
    label += L")";

    float cx = 0.0f, cy = 0.0f;
    int col = 0;
    size_t drawnStitches = 0;
    bool sequinMode = false;

    for (size_t p = 512u; p + 3u <= size && pts.size() < 300000u; p += 3u) {
        const uint8_t b0 = data[p + 0u], b1 = data[p + 1u], b2 = data[p + 2u];
        if (b0 == 0x00u && b1 == 0x00u && b2 == 0xF3u) break; // End of stitch stream
        if ((b2 & 0x03u) != 0x03u) break;                     // Valid Tajima 3-byte records set low 2 bits of byte 2

        if (b0 == 0x00u && b1 == 0x00u && b2 == 0x43u) {
            sequinMode = !sequinMode; // Tajima sequin-mode toggle
            continue;
        }

        int dx = 0, dy = 0;
        if (b0 & 0x01u) dx += 1;
        if (b0 & 0x02u) dx -= 1;
        if (b0 & 0x04u) dx += 9;
        if (b0 & 0x08u) dx -= 9;
        if (b0 & 0x80u) dy += 1;
        if (b0 & 0x40u) dy -= 1;
        if (b0 & 0x20u) dy += 9;
        if (b0 & 0x10u) dy -= 9;

        if (b1 & 0x01u) dx += 3;
        if (b1 & 0x02u) dx -= 3;
        if (b1 & 0x04u) dx += 27;
        if (b1 & 0x08u) dx -= 27;
        if (b1 & 0x80u) dy += 3;
        if (b1 & 0x40u) dy -= 3;
        if (b1 & 0x20u) dy += 27;
        if (b1 & 0x10u) dy -= 27;

        if (b2 & 0x04u) dx += 81;
        if (b2 & 0x08u) dx -= 81;
        if (b2 & 0x20u) dy += 81;
        if (b2 & 0x10u) dy -= 81;

        const bool colorChange = !sequinMode && ((b2 & 0xC0u) == 0xC0u);
        const bool jump = (((b2 & 0x80u) != 0u) && !colorChange) || (sequinMode && ((b2 & 0x40u) != 0u));
        if (pts.empty()) {
            pts.push_back({ cx, cy, col, true });
        }
        cx += static_cast<float>(dx) * 0.1f; // 0.1 mm units
        cy -= static_cast<float>(dy) * 0.1f;
        if (colorChange) {
            col = (col + 1) % 12;
            pts.push_back({ cx, cy, col, true });
        } else {
            if (!jump) ++drawnStitches;
            pts.push_back({ cx, cy, col, jump });
        }
    }
    if (drawnStitches == 0 || pts.size() < 2u) return false;
    return DetailVectorAndRawImg::RenderEmbroideryStitches(pts, label, outInfo);
}

} // namespace Formats
