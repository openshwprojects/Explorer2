#pragma once
// ColorLutCube.h — Adobe / Resolve .cube 1D, 3D & Combined Shaper+3D Color Grading LUT Renderer (.cube)

namespace Formats {

inline bool DecodeColorLutCube(const uint8_t* data, size_t size, ExtendedImageInfo& outInfo) {
    if (!data || size < 10) return false;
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
    int size1d = 0, size3d = 0;
    float dmin[3] = { 0.0f, 0.0f, 0.0f }, dmax[3] = { 1.0f, 1.0f, 1.0f };
    std::string title;

    auto parseFloats = [](std::string_view s, float* outF, size_t maxN) -> size_t {
        char buf[256] = {};
        std::memcpy(buf, s.data(), std::min<size_t>(s.size(), sizeof(buf) - 1u));
        size_t n = 0;
        const char* c = buf;
        while (*c && n < maxN) {
            char* ep = nullptr;
            const float v = std::strtof(c, &ep);
            if (ep == c || !std::isfinite(v)) break;
            outF[n++] = v;
            c = ep;
        }
        return n;
    };

    for (size_t pos = 0; pos < sv.size() && table.size() <= 130u * 130u * 130u + 65536u;) {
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
        if (ln.rfind("LUT_3D_SIZE", 0) == 0) {
            float v = 0.0f;
            if (parseFloats(ln.substr(11), &v, 1) == 1) {
                if (v < 2.0f || v > 129.0f) return false;
                size3d = static_cast<int>(v);
            }
            continue;
        }
        if (ln.rfind("LUT_1D_SIZE", 0) == 0) {
            float v = 0.0f;
            if (parseFloats(ln.substr(11), &v, 1) == 1) {
                if (v < 2.0f || v > 65536.0f) return false;
                size1d = static_cast<int>(v);
            }
            continue;
        }
        if (ln.rfind("DOMAIN_MIN", 0) == 0) {
            float tmp[3] = {};
            if (parseFloats(ln.substr(10), tmp, 3) == 3) { dmin[0] = tmp[0]; dmin[1] = tmp[1]; dmin[2] = tmp[2]; }
            continue;
        }
        if (ln.rfind("DOMAIN_MAX", 0) == 0) {
            float tmp[3] = {};
            if (parseFloats(ln.substr(10), tmp, 3) == 3) { dmax[0] = tmp[0]; dmax[1] = tmp[1]; dmax[2] = tmp[2]; }
            continue;
        }
        if (ln.rfind("LUT_3D_INPUT_RANGE", 0) == 0 || ln.rfind("LUT_1D_INPUT_RANGE", 0) == 0) {
            float tmp[2] = {};
            if (parseFloats(ln.substr(18), tmp, 2) == 2) {
                dmin[0] = dmin[1] = dmin[2] = tmp[0];
                dmax[0] = dmax[1] = dmax[2] = tmp[1];
            }
            continue;
        }
        if (!((ln[0] >= '0' && ln[0] <= '9') || ln[0] == '.' || ln[0] == '-' || ln[0] == '+')) continue;

        float nums[4] = {};
        if (parseFloats(ln, nums, 4) != 3u) continue;
        table.push_back({ nums[0], nums[1], nums[2] });
    }
    if (table.empty()) return false;

    if (size3d == 0 && size1d == 0) {
        const int cbrtN = static_cast<int>(std::lround(std::cbrt(static_cast<double>(table.size()))));
        if (cbrtN >= 2 && cbrtN <= 129 && static_cast<size_t>(cbrtN) * cbrtN * cbrtN == table.size()) {
            size3d = cbrtN;
        }
    }

    const size_t n3 = (size3d >= 2 && size3d <= 129) ? (static_cast<size_t>(size3d) * size3d * size3d) : 0u;
    const size_t n1 = (size1d >= 2 && size1d <= 65536) ? static_cast<size_t>(size1d) : 0u;

    // Resolve combined 1D shaper + 3D cube (.cube files containing both LUT_1D_SIZE M and LUT_3D_SIZE N)
    if (n1 > 0 && n3 > 0 && table.size() >= n1 + n3) {
        std::vector<Rgb> shaper(table.begin(), table.begin() + static_cast<ptrdiff_t>(n1));
        std::vector<Rgb> cube(table.begin() + static_cast<ptrdiff_t>(n1), table.begin() + static_cast<ptrdiff_t>(n1 + n3));
        std::vector<Rgb> baked(n3);

        auto eval1d = [&](float u, int ch) -> float {
            const float t = std::clamp(u, 0.0f, 1.0f) * static_cast<float>(size1d - 1);
            const int i0 = std::min(static_cast<int>(t), size1d - 2);
            const float f = t - static_cast<float>(i0);
            const Rgb& a = shaper[static_cast<size_t>(i0)];
            const Rgb& b = shaper[static_cast<size_t>(i0 + 1)];
            const float av = (ch == 0) ? a.r : (ch == 1) ? a.g : a.b;
            const float bv = (ch == 0) ? b.r : (ch == 1) ? b.g : b.b;
            return av + (bv - av) * f;
        };
        auto eval3d = [&](float r, float g, float b) -> Rgb {
            float tc[3] = {
                std::clamp(r, 0.0f, 1.0f) * static_cast<float>(size3d - 1),
                std::clamp(g, 0.0f, 1.0f) * static_cast<float>(size3d - 1),
                std::clamp(b, 0.0f, 1.0f) * static_cast<float>(size3d - 1)
            };
            int ii[3]; float ff[3];
            for (int k = 0; k < 3; ++k) {
                ii[k] = std::min(static_cast<int>(tc[k]), size3d - 2);
                ff[k] = tc[k] - static_cast<float>(ii[k]);
            }
            auto at = [&](int ir, int ig, int ib) -> const Rgb& {
                return cube[(static_cast<size_t>(ib) * size3d + ig) * size3d + ir];
            };
            auto lrp = [](const Rgb& a, const Rgb& b2, float f) {
                return Rgb{ a.r + (b2.r - a.r) * f, a.g + (b2.g - a.g) * f, a.b + (b2.b - a.b) * f };
            };
            Rgb c00 = lrp(at(ii[0], ii[1], ii[2]),     at(ii[0] + 1, ii[1], ii[2]),     ff[0]);
            Rgb c10 = lrp(at(ii[0], ii[1] + 1, ii[2]), at(ii[0] + 1, ii[1] + 1, ii[2]), ff[0]);
            Rgb c01 = lrp(at(ii[0], ii[1], ii[2] + 1), at(ii[0] + 1, ii[1], ii[2] + 1), ff[0]);
            Rgb c11 = lrp(at(ii[0], ii[1] + 1, ii[2] + 1), at(ii[0] + 1, ii[1] + 1, ii[2] + 1), ff[0]);
            return lrp(lrp(c00, c10, ff[1]), lrp(c01, c11, ff[1]), ff[2]);
        };

        for (int ib = 0; ib < size3d; ++ib) {
            const float sb = eval1d(static_cast<float>(ib) / static_cast<float>(size3d - 1), 2);
            for (int ig = 0; ig < size3d; ++ig) {
                const float sg = eval1d(static_cast<float>(ig) / static_cast<float>(size3d - 1), 1);
                for (int ir = 0; ir < size3d; ++ir) {
                    const float sr = eval1d(static_cast<float>(ir) / static_cast<float>(size3d - 1), 0);
                    baked[(static_cast<size_t>(ib) * size3d + ig) * size3d + ir] = eval3d(sr, sg, sb);
                }
            }
        }
        std::wstring name = L"1D+3D Shaper Color LUT (" + std::to_wstring(size1d) + L"+" + std::to_wstring(size3d) + L"\xB3 Cube)";
        if (!title.empty()) name += L" \u2014 " + PathUtils::Utf8ToWide(title);
        return DetailColorLut::RenderColorLutTestCard(baked, true, size3d, false, 0, false, dmin, dmax, name, outInfo);
    }

    const bool use3d = (n3 > 0 && table.size() >= n3);
    const bool use1d = (!use3d && n1 > 0 && table.size() >= n1);
    if (!use3d && !use1d) return false;

    std::wstring name = use3d ? (L"3D Color Grading LUT (" + std::to_wstring(size3d) + L"\xB3 Cube)")
                              : (L"1D Color LUT (" + std::to_wstring(size1d) + L" entries)");
    if (!title.empty()) name += L" \u2014 " + PathUtils::Utf8ToWide(title);
    return DetailColorLut::RenderColorLutTestCard(table, use3d, size3d, use1d, size1d, false, dmin, dmax, name, outInfo);
}

} // namespace Formats
