#pragma once
// EmbroideryPes.h — Brother Industrial Embroidery PEC/PES Stitch Renderer (.pes)

namespace Formats {

inline bool DecodeEmbroideryPes(const uint8_t* data, size_t size, ExtendedImageInfo& outInfo) {
    if (!data || size < 64 || std::memcmp(data, "#PES", 4) != 0) return false;
    if (data[4] < '0' || data[4] > '9') return false;

    const uint32_t pecOff = ByteIO::RdU32LE(data + 8);
    if (pecOff < 12u || pecOff > size || 532u > size - pecOff) return false; // 32-bit overflow-safe

    // Extract Brother PEC 19-char ASCII design label ("LA:...") at pecOff + 0..19
    std::string designTitle;
    if (std::memcmp(data + pecOff, "LA:", 3) == 0) {
        for (size_t i = 3u; i < 19u && data[pecOff + i] != '\r' && data[pecOff + i] != 0u; ++i) {
            if (data[pecOff + i] >= 0x20u && data[pecOff + i] <= 0x7Eu) {
                designTitle.push_back(static_cast<char>(data[pecOff + i]));
            }
        }
        while (!designTitle.empty() && designTitle.back() == ' ') designTitle.pop_back();
    }

    // Authentic Brother PEC 65-entry thread catalog RGB table (indices 0..64)
    static constexpr uint8_t kBrotherPecThreads[65][3] = {
        {240,240,240}, { 14, 31,124}, { 10, 85,163}, {  0,135,119}, { 75,107,175},
        {237, 23, 31}, {209, 92,  0}, {145, 54,151}, {228,154,203}, {145, 95,172},
        {158,214,125}, {232,169,  0}, {254,186, 53}, {255,255,  0}, {112,188, 31},
        {186,152,  0}, {168,168,168}, {125,111,  0}, {255,255,179}, { 79, 85, 86},
        { 40, 40, 44}, { 11, 61,145}, {119,  1,118}, { 41, 49, 51}, { 42, 19,  1},
        {246, 74,138}, {178,118, 36}, {252,187,197}, {254, 55, 15}, {240,240,240},
        {106, 28,138}, {168,221,196}, { 37,132,187}, {254,179, 67}, {255,243,107},
        {208,166, 96}, {209, 84,  0}, {102,186, 73}, { 19, 74, 70}, {135,135,135},
        {216,204,198}, { 67, 86,  7}, {253,217,222}, {249,103,173}, {  0, 56, 34},
        {178,175,212}, {104,106,176}, {225,195,180}, {231, 86,102}, { 86, 44, 29},
        { 19, 43, 26}, {199,  1, 86}, {254,158, 50}, {168,222,235}, {  0,103, 62},
        { 78, 41,144}, { 47,126, 32}, {255,204,204}, {255,217, 17}, {  9, 91,166},
        {240,249,112}, {227,243, 91}, {255,153,  0}, {255,240,141}, {255,200,200}
    };

    const uint8_t numColors = data[pecOff + 48u];
    std::vector<int> pecPalette;
    for (int i = 0; i <= static_cast<int>(numColors) && i < 128 &&
                    49u + static_cast<size_t>(i) < size - pecOff; ++i)
    {
        const uint8_t rawIdx = data[pecOff + 49u + static_cast<size_t>(i)];
        pecPalette.push_back((rawIdx > 0u && rawIdx < 65u) ? static_cast<int>(rawIdx) : static_cast<int>((i * 5 + 1) % 64 + 1));
    }
    if (pecPalette.empty()) pecPalette.push_back(5);

    std::vector<DetailVectorAndRawImg::StitchPt> pts;
    size_t sp = pecOff + 532u; // PEC stitch data starts right after 512-byte header + 20-byte graphic header
    float cx = 0.0f, cy = 0.0f;
    int colIdx = 0;
    size_t drawnStitches = 0;

    while (sp < size && pts.size() < 250000u) {
        const uint8_t v1 = data[sp++];
        if (v1 == 0xFFu && (sp >= size || data[sp] == 0x00u)) break; // End of PEC
        if (v1 == 0xFEu && sp + 1u < size && data[sp] == 0xB0u) {
            sp += 2u; // Color change
            colIdx = (colIdx + 1) % static_cast<int>(pecPalette.size());
            pts.push_back({ cx, cy, pecPalette[static_cast<size_t>(colIdx)], true });
            continue;
        }
        bool jump = false;
        int dx = 0, dy = 0;
        if ((v1 & 0x80u) == 0u) {
            dx = (v1 >= 0x40u) ? (static_cast<int>(v1) - 0x80) : static_cast<int>(v1);
        } else {
            if (sp >= size) break;
            const uint8_t b2 = data[sp++];
            if (v1 & 0x30u) jump = true;
            int d12 = ((v1 & 0x0Fu) << 8) | b2;
            if (d12 & 0x800) d12 -= 0x1000;
            dx = d12;
        }
        if (sp >= size) break;
        const uint8_t v2 = data[sp++];
        if ((v2 & 0x80u) == 0u) {
            dy = (v2 >= 0x40u) ? (static_cast<int>(v2) - 0x80) : static_cast<int>(v2);
        } else {
            if (sp >= size) break;
            const uint8_t b2 = data[sp++];
            if (v2 & 0x30u) jump = true;
            int d12 = ((v2 & 0x0Fu) << 8) | b2;
            if (d12 & 0x800) d12 -= 0x1000;
            dy = d12;
        }
        if (pts.empty()) {
            pts.push_back({ cx, cy, pecPalette[static_cast<size_t>(colIdx)], true });
        }
        cx += static_cast<float>(dx) * 0.1f;
        cy += static_cast<float>(dy) * 0.1f;
        if (!jump) ++drawnStitches;
        pts.push_back({ cx, cy, pecPalette[static_cast<size_t>(colIdx)], jump });
    }
    if (drawnStitches == 0 || pts.size() < 2u) return false;

    std::wstring label = L"Brother Embroidery Stitch Design (.pes";
    if (!designTitle.empty()) label += L" \u2014 " + PathUtils::Utf8ToWide(designTitle);
    label += L")";
    return DetailVectorAndRawImg::RenderEmbroideryStitches(pts, label, outInfo, kBrotherPecThreads, 65);
}

} // namespace Formats
