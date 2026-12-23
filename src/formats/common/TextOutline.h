#pragma once
// TextOutline.h — Turns text into glyph outlines for the readers of vector pictures (SVG and others).
//
// On Windows DirectWrite chooses the fonts, joins the letters (kerning, ligatures, Arabic) and gives the outlines. In
// the Linux build the font files are looked up below the usual folders and read with FontOutlineCommon.h, one letter
// after the other. The outlines are paths in pixels at the asked size: the pen starts at 0,0 on the baseline, y grows
// downwards.

namespace Formats::TextOutline {

using Vector::Path;

struct FontSpec {
    std::vector<std::wstring> families;      // wishes in order; generic names of CSS ("sans-serif") are understood
    double size = 16.0;
    int weight = 400;
    bool italic = false;
    bool plain = false;          // letter after letter, without kerning and ligatures, as GDI writes
};

struct Glyph {
    size_t first = 0, count = 0;             // the characters (wchar_t) it stands for; count 0: a further part of them
    double x = 0.0, y = 0.0;                 // where its origin goes
    double advance = 0.0;
    std::shared_ptr<const Path> outline;     // may be null (space)
    double scale = 1.0;                      // of the outline
};

struct Run {
    std::vector<Glyph> glyphs;
    double advance = 0.0;
    double ascent = 0.0, descent = 0.0, xHeight = 0.0, capHeight = 0.0;
    double underlinePos = 0.0, underlineThickness = 0.0, strikePos = 0.0;      // positions above the baseline
    double lineGap = 0.0;
    double boxAscent = 0.0, boxDescent = 0.0;                                   // of the largest letters the font has
};

inline std::wstring LowerAscii(std::wstring s) {
    for (wchar_t& c : s) if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c + 32);
    return s;
}

// Splits what programs write into one name ("Arial-BoldMT", "MyriadPro-SemiboldIt", "Helvetica-Oblique") and says
// which well-known family to take when the wished one is not installed
struct FamilyGuess {
    std::wstring family;         // the name without the style
    std::wstring substitute;     // what to use when `family` is not installed
    bool bold = false, italic = false;
};
inline FamilyGuess GuessFamily(const std::wstring& name) {
    FamilyGuess g;
    std::wstring s = name;
    const std::wstring low = LowerAscii(s);
    const size_t dash = low.find(L'-');
    if (dash != std::wstring::npos && dash > 0) {
        const std::wstring style = low.substr(dash + 1);
        const bool known = style.empty() || style.find(L"bold") != std::wstring::npos || style.find(L"italic") != std::wstring::npos ||
            style.find(L"oblique") != std::wstring::npos || style.find(L"regular") != std::wstring::npos || style.find(L"roman") != std::wstring::npos ||
            style.find(L"light") != std::wstring::npos || style.find(L"medium") != std::wstring::npos || style.find(L"black") != std::wstring::npos ||
            style.find(L"book") != std::wstring::npos || style.find(L"semi") != std::wstring::npos || style.find(L"cond") != std::wstring::npos;
        if (known) {
            g.bold = style.find(L"bold") != std::wstring::npos || style.find(L"black") != std::wstring::npos;
            g.italic = style.find(L"it") != std::wstring::npos || style.find(L"oblique") != std::wstring::npos;
            s = s.substr(0, dash);
        }
    }
    const std::wstring base = LowerAscii(s);
    const auto has = [&](const wchar_t* t) { return base.find(t) != std::wstring::npos; };
    if (base == L"arialmt") s = L"Arial";
    else if (base == L"timesnewromanpsmt" || base == L"timesnewromanps") s = L"Times New Roman";
    else if (base == L"couriernewpsmt" || base == L"couriernewps") s = L"Courier New";
    g.family = s;
    if (has(L"mono") || has(L"courier") || has(L"consol") || has(L"menlo") || has(L"typewriter") || has(L"code") || has(L"fixed") || has(L"cmtt")) {
        g.substitute = has(L"courier") ? L"Courier New" : L"Consolas";
    } else if ((has(L"serif") && !has(L"sans")) || has(L"times") || has(L"roman") || has(L"georgia") || has(L"garamond") || has(L"palatino") ||
               has(L"cambria") || has(L"minion") || has(L"bookman") || has(L"libertine") || has(L"nimbusrom") || has(L"cmr") || has(L"stix") || has(L"century")) {
        g.substitute = L"Times New Roman";
    } else if (has(L"comic") || has(L"cursive")) {
        g.substitute = L"Comic Sans MS";
    } else {
        g.substitute = L"Arial";
    }
    return g;
}

inline const wchar_t* GenericFamily(const std::wstring& low) {
    if (low == L"sans-serif" || low == L"ui-sans-serif") return L"Arial";
    if (low == L"serif" || low == L"ui-serif") return L"Times New Roman";
    if (low == L"monospace" || low == L"ui-monospace") return L"Consolas";
    if (low == L"cursive") return L"Comic Sans MS";
    if (low == L"fantasy") return L"Impact";
    if (low == L"system-ui" || low == L"-apple-system" || low == L"blinkmacsystemfont" || low == L"ui-rounded") return L"Segoe UI";
    return nullptr;
}

inline std::wstring LettersOfGlyphs(const std::wstring& numbers) {
    std::wstring s;
    for (const wchar_t c : numbers) s.push_back(c >= 3 && c <= 97 ? static_cast<wchar_t>(c + 29) : L' ');
    return s;
}

#if defined(_WIN32)

namespace DetailDWrite {

class PathSink final : public ID2D1SimplifiedGeometrySink {
public:
    explicit PathSink(Path& out) : m_out(out) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** ppv) override {
        if (iid == __uuidof(IUnknown) || iid == __uuidof(ID2D1SimplifiedGeometrySink)) { *ppv = this; return S_OK; }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    void STDMETHODCALLTYPE SetFillMode(D2D1_FILL_MODE) override {}
    void STDMETHODCALLTYPE SetSegmentFlags(D2D1_PATH_SEGMENT) override {}
    void STDMETHODCALLTYPE BeginFigure(D2D1_POINT_2F p, D2D1_FIGURE_BEGIN) override { m_out.MoveTo(p.x, p.y); }
    void STDMETHODCALLTYPE AddLines(const D2D1_POINT_2F* p, UINT32 n) override {
        for (UINT32 i = 0; i < n; ++i) m_out.LineTo(p[i].x, p[i].y);
    }
    void STDMETHODCALLTYPE AddBeziers(const D2D1_BEZIER_SEGMENT* s, UINT32 n) override {
        for (UINT32 i = 0; i < n; ++i) m_out.CubicTo(s[i].point1.x, s[i].point1.y, s[i].point2.x, s[i].point2.y, s[i].point3.x, s[i].point3.y);
    }
    void STDMETHODCALLTYPE EndFigure(D2D1_FIGURE_END) override { m_out.Close(); }
    HRESULT STDMETHODCALLTYPE Close() override { return S_OK; }

private:
    Path& m_out;
};

} // namespace DetailDWrite

class Shaper {
public:
    // Sizes are shaped at this many pixels and scaled, so that tiny or huge user units do not matter
    static constexpr float kEm = 100.0f;

    bool Shape(const std::wstring& text, const FontSpec& spec, Run& out) {
        out = {};
        if (text.empty() || text.size() > 200000u || !(spec.size > 0.0) || !Init()) return false;
        FontSpec s = spec;
        const std::wstring family = Resolve(s);
        const std::wstring key = family + L'\x1' + std::to_wstring(s.weight) + (s.italic ? L"i" : L"n");
        Microsoft::WRL::ComPtr<IDWriteTextFormat>& fmt = m_formats[key];
        const DWRITE_FONT_STYLE style = s.italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL;
        const DWRITE_FONT_WEIGHT weight = static_cast<DWRITE_FONT_WEIGHT>(std::clamp(s.weight, 1, 999));
        if (!fmt) {
            if (FAILED(m_factory->CreateTextFormat(family.c_str(), nullptr, weight, style, DWRITE_FONT_STRETCH_NORMAL, kEm, L"en-us", &fmt)) || !fmt) return false;
            fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
        if (FAILED(m_factory->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), fmt.Get(), 1.0e6f, 1.0e4f, &layout)) || !layout) return false;
        Microsoft::WRL::ComPtr<IDWriteTextLayout1> layout1;
        if (!s.plain && SUCCEEDED(layout.As(&layout1)) && layout1) layout1->SetPairKerning(TRUE, { 0, static_cast<UINT32>(text.size()) });
        if (s.plain && !m_noFeatures && SUCCEEDED(m_factory->CreateTypography(&m_noFeatures)) && m_noFeatures) {
            for (const DWRITE_FONT_FEATURE_TAG tag : { DWRITE_FONT_FEATURE_TAG_STANDARD_LIGATURES, DWRITE_FONT_FEATURE_TAG_CONTEXTUAL_LIGATURES,
                                                       DWRITE_FONT_FEATURE_TAG_CONTEXTUAL_ALTERNATES, DWRITE_FONT_FEATURE_TAG_KERNING }) {
                m_noFeatures->AddFontFeature({ tag, 0 });
            }
        }
        if (s.plain && m_noFeatures) layout->SetTypography(m_noFeatures.Get(), { 0, static_cast<UINT32>(text.size()) });
        const double k = spec.size / kEm;
        Renderer renderer(*this, out, k);
        if (FAILED(layout->Draw(nullptr, &renderer, 0.0f, 0.0f))) return false;
        DWRITE_TEXT_METRICS tm = {};
        if (SUCCEEDED(layout->GetMetrics(&tm))) out.advance = tm.widthIncludingTrailingWhitespace * k;
        Metrics(family, weight, style, spec.size, out);
        return true;
    }

    // The same for numbers of glyphs. Without the wished font they are taken as the letters they stand for in the
    // usual order of the glyphs, where the space is number 3
    bool ShapeGlyphs(const std::wstring& numbers, const FontSpec& spec, Run& out) {
        out = {};
        if (numbers.empty() || numbers.size() > 200000u || !(spec.size > 0.0) || !Init()) return false;
        FontSpec s = spec;
        const std::wstring family = Resolve(s);
        if (s.families.empty() || LowerAscii(s.families[0]) != LowerAscii(family)) return Shape(LettersOfGlyphs(numbers), spec, out);
        const DWRITE_FONT_STYLE style = s.italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL;
        const DWRITE_FONT_WEIGHT weight = static_cast<DWRITE_FONT_WEIGHT>(std::clamp(s.weight, 1, 999));
        Microsoft::WRL::ComPtr<IDWriteFontFace>& face = m_byName[family + L'\x1' + std::to_wstring(s.weight) + (s.italic ? L"i" : L"n")];
        if (!face) {
            UINT32 index = 0;
            BOOL exists = FALSE;
            Microsoft::WRL::ComPtr<IDWriteFontFamily> fam;
            Microsoft::WRL::ComPtr<IDWriteFont> font;
            if (FAILED(m_fonts->FindFamilyName(family.c_str(), &index, &exists)) || !exists || FAILED(m_fonts->GetFontFamily(index, &fam)) ||
                FAILED(fam->GetFirstMatchingFont(weight, DWRITE_FONT_STRETCH_NORMAL, style, &font)) || !font || FAILED(font->CreateFontFace(&face)) || !face) return false;
        }
        DWRITE_FONT_METRICS fm = {};
        face->GetMetrics(&fm);
        if (fm.designUnitsPerEm == 0) return false;
        for (size_t i = 0; i < numbers.size(); ++i) {
            const UINT16 number = static_cast<UINT16>(numbers[i]);
            DWRITE_GLYPH_METRICS gm = {};
            Glyph g;
            g.first = i;
            g.count = 1;
            g.x = out.advance;
            if (SUCCEEDED(face->GetDesignGlyphMetrics(&number, 1, &gm, FALSE))) g.advance = gm.advanceWidth * spec.size / fm.designUnitsPerEm;
            g.scale = spec.size / kEm;
            g.outline = Outline(face.Get(), number, false);
            out.advance += g.advance;
            out.glyphs.push_back(std::move(g));
        }
        Metrics(family, weight, style, spec.size, out);
        return true;
    }

private:
    struct Face {
        Microsoft::WRL::ComPtr<IDWriteFontFace> face;
        std::unordered_map<uint32_t, std::shared_ptr<const Path>> outlines;
    };
    Microsoft::WRL::ComPtr<IDWriteFactory> m_factory;
    Microsoft::WRL::ComPtr<IDWriteFontCollection> m_fonts;
    std::map<std::wstring, Microsoft::WRL::ComPtr<IDWriteTextFormat>> m_formats;
    std::map<std::wstring, bool> m_installed;
    std::map<IDWriteFontFace*, Face> m_faces;
    std::map<std::wstring, DWRITE_FONT_METRICS1> m_metrics;
    std::map<std::wstring, Microsoft::WRL::ComPtr<IDWriteFontFace>> m_byName;
    Microsoft::WRL::ComPtr<IDWriteTypography> m_noFeatures;
    bool m_tried = false;

    bool Init() {
        if (!m_tried) {
            m_tried = true;
            if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(m_factory.GetAddressOf()))) && m_factory) {
                m_factory->GetSystemFontCollection(&m_fonts, FALSE);
            }
        }
        return m_factory && m_fonts;
    }
    bool Installed(const std::wstring& name) {
        if (name.empty()) return false;
        const auto it = m_installed.find(name);
        if (it != m_installed.end()) return it->second;
        UINT32 index = 0;
        BOOL exists = FALSE;
        const bool ok = SUCCEEDED(m_fonts->FindFamilyName(name.c_str(), &index, &exists)) && exists;
        m_installed[name] = ok;
        return ok;
    }
    std::wstring Resolve(FontSpec& s) {
        std::wstring substitute;
        for (const std::wstring& f : s.families) {
            const std::wstring low = LowerAscii(f);
            if (const wchar_t* generic = GenericFamily(low)) {
                if (Installed(generic)) return generic;
                continue;
            }
            if (Installed(f)) return f;
            const FamilyGuess g = GuessFamily(f);
            if (g.family != f && Installed(g.family)) {
                if (g.bold) s.weight = std::max(s.weight, 700);
                s.italic = s.italic || g.italic;
                return g.family;
            }
            if (low == L"helvetica" || low == L"times" || low == L"courier") {      // Windows itself stands in for these
                if (Installed(g.substitute)) return g.substitute;
            }
            if (substitute.empty()) {
                substitute = g.substitute;
                if (g.bold) s.weight = std::max(s.weight, 700);
                s.italic = s.italic || g.italic;
            }
        }
        if (!substitute.empty() && Installed(substitute)) return substitute;
        return s.families.empty() ? L"Times New Roman" : L"Arial";
    }
    void Metrics(const std::wstring& family, DWRITE_FONT_WEIGHT weight, DWRITE_FONT_STYLE style, double size, Run& out) {
        DWRITE_FONT_METRICS1& m = m_metrics[family + L'\x1' + std::to_wstring(static_cast<int>(weight)) + (style == DWRITE_FONT_STYLE_NORMAL ? L"n" : L"i")];
        if (m.designUnitsPerEm == 0) {
            UINT32 index = 0;
            BOOL exists = FALSE;
            Microsoft::WRL::ComPtr<IDWriteFontFamily> fam;
            Microsoft::WRL::ComPtr<IDWriteFont> font;
            if (SUCCEEDED(m_fonts->FindFamilyName(family.c_str(), &index, &exists)) && exists && SUCCEEDED(m_fonts->GetFontFamily(index, &fam)) &&
                SUCCEEDED(fam->GetFirstMatchingFont(weight, DWRITE_FONT_STRETCH_NORMAL, style, &font)) && font) {
                Microsoft::WRL::ComPtr<IDWriteFont1> font1;
                if (SUCCEEDED(font.As(&font1)) && font1) {
                    font1->GetMetrics(&m);
                } else {
                    font->GetMetrics(&m);
                    m.glyphBoxTop = static_cast<INT16>(m.ascent);
                    m.glyphBoxBottom = static_cast<INT16>(-static_cast<int>(m.descent));
                }
            }
        }
        if (m.designUnitsPerEm == 0) { out.ascent = size * 0.9; out.descent = size * 0.2; out.xHeight = size * 0.5; out.capHeight = size * 0.7; return; }
        const double k = size / m.designUnitsPerEm;
        out.ascent = m.ascent * k;
        out.descent = m.descent * k;
        out.xHeight = m.xHeight * k;
        out.capHeight = m.capHeight * k;
        out.underlinePos = m.underlinePosition * k;
        out.underlineThickness = m.underlineThickness * k;
        out.strikePos = m.strikethroughPosition * k;
        out.lineGap = m.lineGap * k;
        out.boxAscent = m.glyphBoxTop * k;
        out.boxDescent = -m.glyphBoxBottom * k;
    }
    std::shared_ptr<const Path> Outline(IDWriteFontFace* face, UINT16 glyph, bool sideways) {
        Face& f = m_faces[face];
        if (!f.face) f.face = face;                  // keeps the face, and with it the key, alive
        const uint32_t key = glyph | (sideways ? 0x10000u : 0u);
        const auto it = f.outlines.find(key);
        if (it != f.outlines.end()) return it->second;
        auto path = std::make_shared<Path>();
        path->pixelScale = 2.0;
        DetailDWrite::PathSink sink(*path);
        if (FAILED(face->GetGlyphRunOutline(kEm, &glyph, nullptr, nullptr, 1, sideways ? TRUE : FALSE, FALSE, &sink)) || path->Empty()) path.reset();
        f.outlines[key] = path;
        return path;
    }

    class Renderer final : public IDWriteTextRenderer {
    public:
        Renderer(Shaper& owner, Run& out, double k) : m_owner(owner), m_out(out), m_k(k) {}
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** ppv) override {
            if (iid == __uuidof(IUnknown) || iid == __uuidof(IDWritePixelSnapping) || iid == __uuidof(IDWriteTextRenderer)) { *ppv = this; return S_OK; }
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
        ULONG STDMETHODCALLTYPE Release() override { return 1; }
        HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*, BOOL* disabled) override { *disabled = TRUE; return S_OK; }
        HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*, DWRITE_MATRIX* m) override { *m = { 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f }; return S_OK; }
        HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*, FLOAT* v) override { *v = 1.0f; return S_OK; }
        HRESULT STDMETHODCALLTYPE DrawUnderline(void*, FLOAT, FLOAT, const DWRITE_UNDERLINE*, IUnknown*) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE DrawStrikethrough(void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*, IUnknown*) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE DrawInlineObject(void*, FLOAT, FLOAT, IDWriteInlineObject*, BOOL, BOOL, IUnknown*) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE DrawGlyphRun(void*, FLOAT x, FLOAT, DWRITE_MEASURING_MODE, const DWRITE_GLYPH_RUN* run,
                                               const DWRITE_GLYPH_RUN_DESCRIPTION* desc, IUnknown*) override {
            const bool rtl = (run->bidiLevel & 1u) != 0u;
            // The first glyph of every cluster stands for the cluster's characters
            std::vector<std::pair<size_t, size_t>> chars(run->glyphCount, { 0u, 0u });
            if (desc && desc->clusterMap) {
                for (UINT32 i = 0; i < desc->stringLength;) {
                    UINT32 e = i + 1u;
                    while (e < desc->stringLength && desc->clusterMap[e] == desc->clusterMap[i]) ++e;
                    if (desc->clusterMap[i] < run->glyphCount) chars[desc->clusterMap[i]] = { desc->textPosition + i, e - i };
                    i = e;
                }
            }
            const double scale = run->fontEmSize / kEm;
            double pen = x;
            for (UINT32 i = 0; i < run->glyphCount; ++i) {
                const double adv = run->glyphAdvances ? run->glyphAdvances[i] : 0.0;
                if (rtl) pen -= adv;
                Glyph g;
                g.first = chars[i].first;
                g.count = chars[i].second;
                const double ox = run->glyphOffsets ? run->glyphOffsets[i].advanceOffset : 0.0;
                const double oy = run->glyphOffsets ? run->glyphOffsets[i].ascenderOffset : 0.0;
                g.x = (pen + (rtl ? -ox : ox)) * m_k;
                g.y = -oy * m_k;
                g.advance = adv * m_k;
                g.outline = m_owner.Outline(run->fontFace, run->glyphIndices[i], run->isSideways != FALSE);
                g.scale = scale * m_k;
                m_out.glyphs.push_back(std::move(g));
                if (!rtl) pen += adv;
            }
            return S_OK;
        }

    private:
        Shaper& m_owner;
        Run& m_out;
        double m_k;
    };
};

#else // the Linux build

namespace DetailUnixFonts {

struct FontFile {
    std::vector<uint8_t> bytes;
    FontOutline::ParsedSfnt sfnt;
    FontOutline::ParsedCffFont cff;
    std::mutex lock;
    std::unordered_map<uint16_t, std::shared_ptr<const Path>> outlines;

    bool Load(const std::string& path) {
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in) return false;
        const std::streamoff size = in.tellg();
        if (size < 28 || size > 64 * 1024 * 1024) return false;
        bytes.resize(static_cast<size_t>(size));
        in.seekg(0);
        if (!in.read(reinterpret_cast<char*>(bytes.data()), size)) return false;
        if (!FontOutline::ParseSfntDirectory(bytes.data(), bytes.size(), sfnt) || sfnt.unitsPerEm == 0u) return false;
        if (!(sfnt.tblGlyf.valid && sfnt.tblLoca.valid)) {
            if (sfnt.tblCff1.valid) FontOutline::ParseCffTable(bytes.data() + sfnt.tblCff1.offset, sfnt.tblCff1.length, false, cff);
            else if (sfnt.tblCff2.valid) FontOutline::ParseCffTable(bytes.data() + sfnt.tblCff2.offset, sfnt.tblCff2.length, true, cff);
            if (!cff.valid) return false;
        }
        return true;
    }
    std::shared_ptr<const Path> Outline(uint16_t gid) {
        const std::lock_guard<std::mutex> hold(lock);
        const auto it = outlines.find(gid);
        if (it != outlines.end()) return it->second;
        std::vector<FontOutline::EdgeSeg> edges;
        if (cff.valid) {
            const uint8_t* cs = nullptr;
            size_t len = 0;
            if (gid < cff.charStrings.count && cff.charStrings.GetItem(gid, cs, len) && len > 0u) {
                FontOutline::CffBuildState st;
                bool ended = false;
                if (FontOutline::ExecuteCffCharString(cff, cs, len, st, 0, ended)) edges = std::move(st.edges);
            }
        } else {
            int16_t x0 = 0, x1 = 0;
            FontOutline::ExtractGlyphEdges(sfnt, gid, edges, x0, x1, 0);
        }
        std::shared_ptr<Path> path;
        if (!edges.empty()) {
            path = std::make_shared<Path>();
            float ex = 1e30f, ey = 1e30f;
            for (const FontOutline::EdgeSeg& e : edges) {
                if (e.x0 != ex || e.y0 != ey) {
                    path->Close();
                    path->MoveTo(e.x0, -e.y0);
                }
                path->LineTo(e.x1, -e.y1);
                ex = e.x1;
                ey = e.y1;
            }
            path->Close();
        }
        outlines[gid] = path;
        return path;
    }
};

inline std::string Squeeze(const std::string& s) {        // "Noto Sans-Bold" -> "notosansbold"
    std::string r;
    for (char c : s) {
        if (c >= 'A' && c <= 'Z') r.push_back(static_cast<char>(c + 32));
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) r.push_back(c);
    }
    return r;
}

inline const std::map<std::string, std::string>& FontPaths() {
    static const std::map<std::string, std::string> paths = [] {
        std::map<std::string, std::string> r;
        std::vector<std::string> roots = { "/usr/share/fonts", "/usr/local/share/fonts" };
        if (const char* home = std::getenv("HOME")) {
            roots.push_back(std::string(home) + "/.fonts");
            roots.push_back(std::string(home) + "/.local/share/fonts");
        }
        for (const std::string& root : roots) {
            std::error_code ec;
            std::filesystem::recursive_directory_iterator it(root, std::filesystem::directory_options::skip_permission_denied, ec), end;
            for (size_t seen = 0; !ec && it != end && seen < 20000u; it.increment(ec), ++seen) {
                const std::string ext = Squeeze(it->path().extension().string());
                if (ext == "ttf" || ext == "otf" || ext == "ttc") r.emplace(Squeeze(it->path().stem().string()), it->path().string());
            }
        }
        return r;
    }();
    return paths;
}

inline std::shared_ptr<FontFile> Open(const std::string& path) {
    static std::mutex lock;
    static std::map<std::string, std::shared_ptr<FontFile>> files;
    const std::lock_guard<std::mutex> hold(lock);
    const auto it = files.find(path);
    if (it != files.end()) return it->second;
    auto f = std::make_shared<FontFile>();
    if (!f->Load(path)) f.reset();
    files[path] = f;
    return f;
}

} // namespace DetailUnixFonts

class Shaper {
public:
    bool Shape(const std::wstring& text, const FontSpec& spec, Run& out) {
        out = {};
        if (text.empty() || text.size() > 200000u || !(spec.size > 0.0)) return false;
        const std::vector<Choice>& fonts = Resolve(spec);
        if (fonts.empty()) return false;
        const FontOutline::ParsedSfnt& main = fonts[0].file->sfnt;
        const double mk = spec.size / main.unitsPerEm;
        out.ascent = main.ascent * mk;
        out.descent = -main.descent * mk;
        out.boxAscent = main.yMax * mk;
        out.boxDescent = -main.yMin * mk;
        out.xHeight = spec.size * 0.52;
        out.capHeight = spec.size * 0.71;
        out.underlinePos = -spec.size * 0.1;
        out.underlineThickness = spec.size * 0.06;
        out.strikePos = spec.size * 0.27;
        double pen = 0.0;
        for (size_t i = 0; i < text.size(); ++i) {
            const uint32_t cp = static_cast<uint32_t>(text[i]);
            const Choice* pick = &fonts[0];
            uint16_t gid = 0;
            for (const Choice& c : fonts) {
                gid = FontOutline::LookupCmapGlyph(c.file->sfnt, cp);
                if (gid != 0) { pick = &c; break; }
            }
            const double k = spec.size / pick->file->sfnt.unitsPerEm;
            Glyph g;
            g.first = i;
            g.count = 1;
            g.x = pen;
            g.scale = k;
            g.advance = FontOutline::GetGlyphAdvance(pick->file->sfnt, gid) * k;
            if (cp > 32u && cp != 0xA0u) g.outline = pick->file->Outline(gid);
            if (g.outline && pick->slant) {
                auto leaning = std::make_shared<Path>();
                leaning->Append(*g.outline, { 1.0, 0.0, -0.21, 1.0, 0.0, 0.0 });
                g.outline = leaning;
            }
            pen += g.advance;
            out.glyphs.push_back(std::move(g));
        }
        out.advance = pen;
        return true;
    }
    bool ShapeGlyphs(const std::wstring& numbers, const FontSpec& spec, Run& out) {
        out = {};
        if (numbers.empty() || numbers.size() > 200000u || !(spec.size > 0.0)) return false;
        const std::vector<Choice>& fonts = Resolve(spec);
        if (fonts.empty()) return false;
        if (!fonts[0].wished) return Shape(LettersOfGlyphs(numbers), spec, out);
        if (!Shape(L"x", spec, out)) return false;           // for the measures of the font
        out.glyphs.clear();
        out.advance = 0.0;
        const Choice& pick = fonts[0];
        const double k = spec.size / pick.file->sfnt.unitsPerEm;
        for (size_t i = 0; i < numbers.size(); ++i) {
            const uint16_t gid = static_cast<uint16_t>(numbers[i]);
            Glyph g;
            g.first = i;
            g.count = 1;
            g.x = out.advance;
            g.scale = k;
            g.advance = FontOutline::GetGlyphAdvance(pick.file->sfnt, gid) * k;
            g.outline = pick.file->Outline(gid);
            out.advance += g.advance;
            out.glyphs.push_back(std::move(g));
        }
        return true;
    }

private:
    struct Choice {
        std::shared_ptr<DetailUnixFonts::FontFile> file;
        bool slant = false;
        bool wished = false;             // the font asked for, not one that stands in for it
    };
    std::map<std::wstring, std::vector<Choice>> m_known;

    static void Add(std::vector<Choice>& out, const std::string& family, bool bold, bool italic) {
        const auto& paths = DetailUnixFonts::FontPaths();
        const auto tryName = [&](const std::string& name, bool slant) {
            const auto it = paths.find(name);
            if (it == paths.end()) return false;
            std::shared_ptr<DetailUnixFonts::FontFile> f = DetailUnixFonts::Open(it->second);
            if (!f) return false;
            out.push_back({ f, slant });
            return true;
        };
        const std::vector<std::string> weight = bold ? std::vector<std::string>{ "bold", "bd", "b", "semibold" } : std::vector<std::string>{ "", "regular", "r", "book" };
        if (italic) {
            for (const std::string& w : weight) {
                const std::string ww = w == "regular" || w == "r" || w == "book" ? std::string() : w;
                if (tryName(family + ww + "italic", false) || tryName(family + ww + "oblique", false) || tryName(family + (bold ? "bi" : "ri"), false) ||
                    tryName(family + (bold ? "z" : "i"), false)) return;
            }
        }
        for (const std::string& w : weight) if (tryName(family + w, italic)) return;
        for (const char* w : { "", "regular", "r" }) if (tryName(family + w, italic)) return;
    }
    const std::vector<Choice>& Resolve(const FontSpec& spec) {
        std::wstring key = std::to_wstring(spec.weight) + (spec.italic ? L"i" : L"n");
        for (const std::wstring& f : spec.families) key += L'\x1' + f;
        const auto it = m_known.find(key);
        if (it != m_known.end()) return it->second;
        std::vector<Choice>& out = m_known[key];
        bool bold = spec.weight >= 600, italic = spec.italic;
        std::wstring substitute;
        for (const std::wstring& f : spec.families) {
            if (const wchar_t* generic = GenericFamily(LowerAscii(f))) { substitute = generic; break; }
            const FamilyGuess g = GuessFamily(f);
            bold = bold || g.bold;
            italic = italic || g.italic;
            std::string narrow;
            for (wchar_t c : g.family) if (c < 128) narrow.push_back(static_cast<char>(c));
            Add(out, DetailUnixFonts::Squeeze(narrow), bold, italic);
            if (!out.empty()) { out[0].wished = true; break; }
            if (substitute.empty()) substitute = g.substitute;
        }
        const bool mono = substitute == L"Consolas" || substitute == L"Courier New";
        const bool serif = substitute == L"Times New Roman" || (substitute.empty() && spec.families.empty());
        static const char* const kMono[] = { "liberationmono", "dejavusansmono", "notosansmono", "ubuntumono", "freemono" };
        static const char* const kSerif[] = { "liberationserif", "dejavuserif", "notoserif", "freeserif" };
        static const char* const kSans[] = { "liberationsans", "dejavusans", "notosans", "ubuntu", "freesans", "roboto", "opensans" };
        if (mono) for (const char* n : kMono) Add(out, n, bold, italic);
        if (serif) for (const char* n : kSerif) Add(out, n, bold, italic);
        for (const char* n : kSans) Add(out, n, bold, italic);
        for (const char* n : { "notosanscjk", "droidsansfallbackfull", "wqymicrohei", "notosanssymbols2", "symbola" }) Add(out, n, false, false);
        if (out.empty()) {
            const auto& paths = DetailUnixFonts::FontPaths();
            for (const auto& p : paths) {
                if (std::shared_ptr<DetailUnixFonts::FontFile> f = DetailUnixFonts::Open(p.second)) { out.push_back({ f, false }); break; }
            }
        }
        return out;
    }
};

#endif

} // namespace Formats::TextOutline
