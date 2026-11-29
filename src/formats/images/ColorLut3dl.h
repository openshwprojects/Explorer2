#pragma once
// ColorLut3dl.h — Autodesk Lustre / Flame / Assimilate .3dl 3D Color Grading LUT Renderer (.3dl)

namespace Formats {

inline bool DecodeColorLut3dl(const uint8_t* data, size_t size, ExtendedImageInfo& outInfo) {
    if (!data || size < 8) return false;
    const size_t nulScan = std::min<size_t>(size, 8192u);
    for (size_t i = 0; i < nulScan; ++i) {
        if (data[i] == 0u) return false; // Reject binary files
    }

    std::string_view sv(reinterpret_cast<const char*>(data), size);
    if (sv.size() >= 3u && static_cast<uint8_t>(sv[0]) == 0xEFu &&
        static_cast<uint8_t>(sv[1]) == 0xBBu && static_cast<uint8_t>(sv[2]) == 0xBFu)
    {
        sv.remove_prefix(3u);
    }

    using Rgb = DetailColorLut::Rgb;
    std::vector<Rgb> table;
    int meshPoints = 0;
    float shaperMax = 0.0f;
    float dmin[3] = { 0.0f, 0.0f, 0.0f }, dmax[3] = { 1.0f, 1.0f, 1.0f };
    std::string title;
    float maxValue = 0.0f;
    float nums[70] = {};

    for (size_t pos = 0; pos < sv.size() && table.size() <= 130u * 130u * 130u;) {
        size_t eol = sv.find('\n', pos);
        if (eol == std::string_view::npos) eol = sv.size();
        std::string_view ln = sv.substr(pos, eol - pos);
        pos = eol + 1u;
        while (!ln.empty() && (ln.front() == ' ' || ln.front() == '\t')) ln.remove_prefix(1);
        while (!ln.empty() && (ln.back() == ' ' || ln.back() == '\t' || ln.back() == '\r')) ln.remove_suffix(1);
        if (ln.empty() || ln[0] == '#') continue;

        if (ln.rfind("TITLE", 0) == 0) {
            const size_t q1 = ln.find('"'), q2 = ln.rfind('"');
            if (q1 != std::string_view::npos && q2 > q1) title = std::string(ln.substr(q1 + 1, q2 - q1 - 1));
            continue;
        }
        if (ln.rfind("MESH", 0) == 0) {
            // Assimilate Scratch `MESH <inBitDepth> <outBitDepth>` header directive: e.g. `MESH 4 12` => 2^4+1 = 17
            char mbuf[64] = {};
            std::memcpy(mbuf, ln.data() + 4, std::min<size_t>(ln.size() - 4, 63u));
            char* e1 = nullptr;
            const long inBits = std::strtol(mbuf, &e1, 10);
            if (e1 != mbuf && inBits >= 1 && inBits <= 7) {
                meshPoints = (1 << inBits) + 1;
                char* e2 = nullptr;
                const long outBits = std::strtol(e1, &e2, 10);
                if (e2 != e1 && outBits >= 8 && outBits <= 16) {
                    shaperMax = static_cast<float>((1 << outBits) - 1);
                }
            }
            continue;
        }
        if (!((ln[0] >= '0' && ln[0] <= '9') || ln[0] == '.' || ln[0] == '-' || ln[0] == '+')) continue;

        // Parse numbers on a bounded stack buffer (no per-line heap allocations)
        char lbuf[1024] = {};
        std::memcpy(lbuf, ln.data(), std::min<size_t>(ln.size(), sizeof(lbuf) - 1u));
        size_t numCnt = 0;
        const char* c = lbuf;
        while (*c && numCnt < 70u) {
            char* endp = nullptr;
            const float v = std::strtof(c, &endp);
            if (endp == c || !std::isfinite(v)) break;
            nums[numCnt++] = v;
            c = endp;
        }
        if (table.empty() && meshPoints == 0 && numCnt >= 2u && numCnt != 3u) {
            meshPoints = static_cast<int>(numCnt);
            shaperMax = std::max(shaperMax, nums[numCnt - 1u]);
            continue;
        }
        if (table.empty() && meshPoints == 0 && numCnt == 3u) {
            // Distinguish a 3-point shaper line `0 512 1023` from a 3D RGB triplet: strictly ascending starting at 0
            if (nums[0] == 0.0f && nums[1] > 0.0f && nums[2] > nums[1] &&
                std::fabs(nums[1] * 2.0f - nums[2]) <= 2.0f)
            {
                // Peek ahead: if at least 27 triplets follow, this was the 3-node shaper!
                size_t remLines = 0;
                for (size_t k = pos; k < sv.size() && remLines < 30u; ++k) {
                    if (sv[k] == '\n') ++remLines;
                }
                if (remLines >= 26u) {
                    meshPoints = 3;
                    shaperMax = std::max(shaperMax, nums[2]);
                    continue;
                }
            }
        }
        if (numCnt < 3u) continue;
        table.push_back({ nums[0], nums[1], nums[2] });
        maxValue = std::max({ maxValue, nums[0], nums[1], nums[2] });
    }
    if (table.empty()) return false;

    const float peak = std::max(maxValue, shaperMax);
    const float scale = (peak <= 1.5f)    ? 1.0f :
                        (peak <= 1023.5f) ? (1.0f / 1023.0f) :
                        (peak <= 4095.5f) ? (1.0f / 4095.0f) : (1.0f / 65535.0f);
    const int size3d = (meshPoints >= 2)
        ? meshPoints
        : static_cast<int>(std::lround(std::cbrt(static_cast<double>(table.size()))));
    if (size3d < 2 || size3d > 129) return false;
    const size_t req = static_cast<size_t>(size3d) * size3d * size3d;
    if (table.size() < req) return false;

    for (auto& t : table) { t.r *= scale; t.g *= scale; t.b *= scale; }

    std::wstring name = L"3D Color Grading LUT (" + std::to_wstring(size3d) + L"\xB3 3DL)";
    if (!title.empty()) name += L" \u2014 " + PathUtils::Utf8ToWide(title);
    return DetailColorLut::RenderColorLutTestCard(table, true, size3d, false, 0, true, dmin, dmax, name, outInfo);
}

} // namespace Formats
