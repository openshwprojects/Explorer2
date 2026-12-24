#pragma once
// PaletteSwatchCommon.h — Colour conversions, palette text lines and the swatch grid of palette files
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailPalette {

struct Rgb { uint8_t r, g, b; };

inline Rgb HsvToSrgb(double h01, double s01, double v01) {
    h01 = h01 - std::floor(h01);
    s01 = std::clamp(s01, 0.0, 1.0);
    v01 = std::clamp(v01, 0.0, 1.0);
    if (s01 <= 1e-6) {
        uint8_t g = static_cast<uint8_t>(std::clamp(std::lround(v01 * 255.0), 0l, 255l));
        return { g, g, g };
    }
    double hh = h01 * 6.0;
    if (hh >= 6.0) hh = 0.0;
    int sector = static_cast<int>(std::floor(hh));
    double f = hh - static_cast<double>(sector);
    double p = v01 * (1.0 - s01);
    double q = v01 * (1.0 - s01 * f);
    double t = v01 * (1.0 - s01 * (1.0 - f));
    double r = 0.0, g = 0.0, b = 0.0;
    switch (sector) {
        case 0: r = v01; g = t;   b = p;   break;
        case 1: r = q;   g = v01; b = p;   break;
        case 2: r = p;   g = v01; b = t;   break;
        case 3: r = p;   g = q;   b = v01; break;
        case 4: r = t;   g = p;   b = v01; break;
        default:r = v01; g = p;   b = q;   break;
    }
    return {
        static_cast<uint8_t>(std::clamp(std::lround(r * 255.0), 0l, 255l)),
        static_cast<uint8_t>(std::clamp(std::lround(g * 255.0), 0l, 255l)),
        static_cast<uint8_t>(std::clamp(std::lround(b * 255.0), 0l, 255l))
    };
}

// CIE L*a*b* (D50 illuminant, standard for Adobe Photoshop .aco & .ase) -> sRGB (D65 via Bradford chromatic adaptation)
inline Rgb CieLabD50ToSrgb(double L, double a, double b) {
    L = std::clamp(L, 0.0, 100.0);
    a = std::clamp(a, -128.0, 128.0);
    b = std::clamp(b, -128.0, 128.0);

    const double fy = (L + 16.0) / 116.0;
    const double fx = fy + (a / 500.0);
    const double fz = fy - (b / 200.0);

    auto finv = [](double t) -> double {
        constexpr double d = 6.0 / 29.0;
        return (t > d) ? (t * t * t) : (3.0 * d * d * (t - 4.0 / 29.0));
    };

    // D50 reference white: Xn = 0.96422, Yn = 1.00000, Zn = 0.82521
    const double X50 = 0.96422 * finv(fx);
    const double Y50 = 1.00000 * finv(fy);
    const double Z50 = 0.82521 * finv(fz);

    // XYZ(D50) -> linear sRGB(D65) Bradford-adapted matrix
    const double rl =  3.1338561 * X50 - 1.6168667 * Y50 - 0.4906146 * Z50;
    const double gl = -0.9787684 * X50 + 1.9161415 * Y50 + 0.0334540 * Z50;
    const double bl =  0.0719453 * X50 - 0.2289914 * Y50 + 1.4052427 * Z50;

    auto linToSrgb8 = [](double c) -> uint8_t {
        c = std::clamp(c, 0.0, 1.0);
        double s = (c <= 0.0031308) ? (12.92 * c) : (1.055 * std::pow(c, 1.0 / 2.4) - 0.055);
        return static_cast<uint8_t>(std::clamp(std::lround(s * 255.0), 0l, 255l));
    };
    return { linToSrgb8(rl), linToSrgb8(gl), linToSrgb8(bl) };
}

inline std::wstring ReadUtf16BeName(const uint8_t* p, size_t codeUnits) {
    std::wstring ws;
    ws.reserve(codeUnits);
    for (size_t i = 0; i < codeUnits; ++i) {
        uint16_t u = ::Explorer2::ByteIO::RdU16BE(p + i * 2u);
        if (u == 0) break;
        if constexpr (sizeof(wchar_t) == 2) {
            ws.push_back(static_cast<wchar_t>(u));
        } else {
            if (u >= 0xD800u && u <= 0xDBFFu && i + 1 < codeUnits) {
                uint16_t lo = ::Explorer2::ByteIO::RdU16BE(p + (i + 1) * 2u);
                if (lo >= 0xDC00u && lo <= 0xDFFFu) {
                    uint32_t cp = 0x10000u + ((static_cast<uint32_t>(u - 0xD800u) << 10) | (lo - 0xDC00u));
                    ws.push_back(static_cast<wchar_t>(cp));
                    ++i;
                    continue;
                }
            }
            ws.push_back(static_cast<wchar_t>(u));
        }
    }
    return ws;
}

inline void ParseTextPaletteLines(std::string_view sv, std::vector<Rgb>& colors) {
        size_t pos = 0;
        while (pos < sv.size() && colors.size() < 256) {
            size_t eol = sv.find('\n', pos);
            if (eol == std::string_view::npos) eol = sv.size();
            std::string_view ln = sv.substr(pos, eol - pos);
            pos = eol + 1;
            while (!ln.empty() && (ln.front() == ' ' || ln.front() == '\t')) ln.remove_prefix(1);
            if (ln.empty() || ln[0] == '#' || ln.rfind("GIMP", 0) == 0 || ln.rfind("Name:", 0) == 0 ||
                ln.rfind("Columns:", 0) == 0 || ln.rfind("JASC", 0) == 0 || ln == "0100\r" || ln == "0100") {
                continue;
            }
            int r = -1, g = -1, b = -1;
            if (sscanf_s(std::string(ln).c_str(), "%d %d %d", &r, &g, &b) == 3) {
                colors.push_back({
                    static_cast<uint8_t>(std::clamp(r, 0, 255)),
                    static_cast<uint8_t>(std::clamp(g, 0, 255)),
                    static_cast<uint8_t>(std::clamp(b, 0, 255))
                });
            }
        }
}

inline bool RenderPaletteSwatchGrid(const std::vector<Rgb>& colors, ExtendedImageInfo& outInfo) {
    if (colors.empty()) return false;

    const uint32_t cols = 8, cell = 16;
    uint32_t rows = std::max(1u, static_cast<uint32_t>((colors.size() + cols - 1) / cols));
    uint32_t w = cols * cell, h = rows * cell;
    outInfo.width = w;
    outInfo.height = h;
    outInfo.channels = 4;
    outInfo.bitsPerChannel = 8;
    outInfo.formatName = L"Color Palette Swatch (" + std::to_wstring(colors.size()) + L" colors)";
    outInfo.bgraPixels.assign(static_cast<size_t>(w) * h * 4, 255);

    for (size_t i = 0; i < colors.size(); ++i) {
        uint32_t cx = static_cast<uint32_t>(i % cols) * cell;
        uint32_t cy = static_cast<uint32_t>(i / cols) * cell;
        for (uint32_t py = 1; py + 1 < cell; ++py) {
            for (uint32_t px = 1; px + 1 < cell; ++px) {
                uint8_t* dst = &outInfo.bgraPixels[(static_cast<size_t>(cy + py) * w + (cx + px)) * 4];
                dst[0] = colors[i].b; dst[1] = colors[i].g; dst[2] = colors[i].r; dst[3] = 255;
            }
        }
    }
    outInfo.valid = true;
    return true;
}

} // namespace DetailPalette

} // namespace Formats
