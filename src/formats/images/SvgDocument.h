#pragma once
// SvgDocument.h — The parts of an SVG file before anything is drawn: the XML tree, the CSS rules and the values that
// attributes and style properties hold (numbers, lengths, colours, transforms, path data).

namespace Formats::DetailSvg {

using Vector::Bounds;
using Vector::Color;
using Vector::Mat;
using Vector::Path;
using Vector::Pt;

// ---------------------------------------------------------------------------------------------------------------------
// Text helpers
// ---------------------------------------------------------------------------------------------------------------------
inline bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f'; }

inline std::string_view Trim(std::string_view s) {
    while (!s.empty() && IsSpace(s.front())) s.remove_prefix(1);
    while (!s.empty() && IsSpace(s.back())) s.remove_suffix(1);
    return s;
}

inline char LowerChar(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }

inline bool SameText(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) if (LowerChar(a[i]) != LowerChar(b[i])) return false;
    return true;
}

inline bool StartsWith(std::string_view s, std::string_view head) {
    return s.size() >= head.size() && SameText(s.substr(0, head.size()), head);
}

inline void AppendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80u) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x110000u) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

// The next character of UTF-8 text; bytes that are no UTF-8 are taken as Latin-1
inline uint32_t NextUtf8(std::string_view s, size_t& i) {
    const uint8_t c = static_cast<uint8_t>(s[i++]);
    if (c < 0x80u) return c;
    const int more = c >= 0xF0u && c < 0xF5u ? 3 : c >= 0xE0u && c < 0xF0u ? 2 : c >= 0xC2u && c < 0xE0u ? 1 : 0;
    if (more == 0 || i + static_cast<size_t>(more) > s.size()) return c;
    uint32_t cp = c & (0x3Fu >> more);
    for (int k = 0; k < more; ++k) {
        const uint8_t n = static_cast<uint8_t>(s[i + static_cast<size_t>(k)]);
        if ((n & 0xC0u) != 0x80u) return c;
        cp = (cp << 6) | (n & 0x3Fu);
    }
    i += static_cast<size_t>(more);
    return cp;
}

// Reads a number and moves `i` behind it. Independent of the locale.
inline bool ReadNumber(std::string_view s, size_t& i, double& out) {
    size_t p = i;
    bool neg = false;
    if (p < s.size() && (s[p] == '+' || s[p] == '-')) neg = s[p++] == '-';
    double v = 0.0;
    int digits = 0, exp10 = 0;
    for (; p < s.size() && s[p] >= '0' && s[p] <= '9'; ++p, ++digits) {
        if (v < 1e17) v = v * 10.0 + (s[p] - '0'); else ++exp10;
    }
    if (p < s.size() && s[p] == '.') {
        const size_t dot = p++;
        const int before = digits;
        for (; p < s.size() && s[p] >= '0' && s[p] <= '9'; ++p, ++digits) {
            if (v < 1e17) { v = v * 10.0 + (s[p] - '0'); --exp10; }
        }
        if (digits == before && before == 0) { (void)dot; return false; }
    }
    if (digits == 0) return false;
    if (p < s.size() && (s[p] == 'e' || s[p] == 'E')) {
        size_t q = p + 1u;
        bool eneg = false;
        if (q < s.size() && (s[q] == '+' || s[q] == '-')) eneg = s[q++] == '-';
        if (q < s.size() && s[q] >= '0' && s[q] <= '9') {      // "1em" is a length, not an exponent
            int e = 0;
            for (; q < s.size() && s[q] >= '0' && s[q] <= '9'; ++q) if (e < 1000) e = e * 10 + (s[q] - '0');
            exp10 += eneg ? -e : e;
            p = q;
        }
    }
    if (exp10 != 0) v *= std::pow(10.0, std::clamp(exp10, -400, 400));
    out = neg ? -v : v;
    i = p;
    return std::isfinite(out);
}

inline void SkipSeparators(std::string_view s, size_t& i) {
    while (i < s.size() && (IsSpace(s[i]) || s[i] == ',')) ++i;
}

inline std::vector<double> ReadNumbers(std::string_view s, size_t most = 65536u) {
    std::vector<double> r;
    size_t i = 0;
    while (r.size() < most) {
        SkipSeparators(s, i);
        double v = 0.0;
        if (i >= s.size() || !ReadNumber(s, i, v)) break;
        r.push_back(v);
    }
    return r;
}

// ---------------------------------------------------------------------------------------------------------------------
// XML
// ---------------------------------------------------------------------------------------------------------------------
struct Attr {
    std::string_view name, value;
};

struct Node {
    std::string_view tag;             // empty: a piece of text
    std::string_view text;
    std::vector<Attr> attrs;
    int parent = -1, first = -1, last = -1, next = -1;
    int index = 1;                    // the how-manyth element of its parent

    std::string_view Get(std::string_view name) const {
        for (const Attr& a : attrs) if (a.name == name) return a.value;
        return {};
    }
    bool Has(std::string_view name) const {
        for (const Attr& a : attrs) if (a.name == name) return true;
        return false;
    }
};

class Tree {
public:
    std::vector<Node> nodes;          // 0 is a root above the document
    std::unordered_map<std::string_view, int> ids;

    bool Parse(std::string text) {
        m_text = std::move(text);
        const std::string_view s = m_text;
        nodes.push_back({});
        std::vector<int> open{ 0 };
        size_t i = 0;
        while (i < s.size() && nodes.size() < 6000000u) {
            if (s[i] != '<') {
                size_t e = s.find('<', i);
                if (e == std::string_view::npos) e = s.size();
                if (open.size() > 1u) AddText(open.back(), Decode(s.substr(i, e - i)));
                i = e;
                continue;
            }
            if (s.compare(i, 4, "<!--") == 0) {
                const size_t e = s.find("-->", i + 4);
                if (e == std::string_view::npos) break;
                i = e + 3;
                continue;
            }
            if (s.compare(i, 9, "<![CDATA[") == 0) {
                size_t e = s.find("]]>", i + 9);
                if (e == std::string_view::npos) e = s.size();
                if (open.size() > 1u) AddText(open.back(), s.substr(i + 9, e - i - 9));
                i = std::min(s.size(), e + 3);
                continue;
            }
            if (i + 1 < s.size() && s[i + 1] == '?') {
                const size_t e = s.find("?>", i);
                if (e == std::string_view::npos) break;
                i = e + 2;
                continue;
            }
            if (i + 1 < s.size() && s[i + 1] == '!') {
                i = SkipDocType(s, i);
                continue;
            }
            const size_t gt = TagEnd(s, i);
            if (gt == std::string_view::npos) break;
            std::string_view t = s.substr(i + 1, gt - i - 1);
            i = gt + 1;
            if (!t.empty() && t[0] == '/') {
                const std::string_view name = Local(Trim(t.substr(1)));
                for (size_t k = open.size(); k > 1u; --k) {
                    if (nodes[static_cast<size_t>(open[k - 1u])].tag == name) { open.resize(k - 1u); break; }
                }
                continue;
            }
            const bool alone = !t.empty() && t.back() == '/';
            if (alone) t.remove_suffix(1);
            size_t p = 0;
            while (p < t.size() && !IsSpace(t[p])) ++p;
            if (p == 0) continue;
            const std::string_view full = t.substr(0, p);
            if (!m_sawRoot) {
                m_sawRoot = true;
                const size_t colon = full.find(':');
                if (colon != std::string_view::npos) m_prefix = full.substr(0, colon + 1);
            }
            Node n;
            n.tag = Local(full);
            n.parent = open.back();
            ReadAttributes(t.substr(p), n);
            const int id = static_cast<int>(nodes.size());
            Node& up = nodes[static_cast<size_t>(n.parent)];
            int count = 0;
            if (up.last >= 0) {
                int k = up.last;
                count = nodes[static_cast<size_t>(k)].index;
                if (nodes[static_cast<size_t>(k)].tag.empty()) --count;
            }
            n.index = count + 1;
            const std::string_view idValue = n.Get("id");
            if (!idValue.empty()) ids.emplace(idValue, id);
            if (up.last >= 0) nodes[static_cast<size_t>(up.last)].next = id; else up.first = id;
            up.last = id;
            nodes.push_back(std::move(n));
            if (!alone) open.push_back(id);
        }
        return nodes.size() > 1u;
    }

    const Node& At(int i) const { return nodes[static_cast<size_t>(i)]; }

    int Find(std::string_view id) const {
        const auto it = ids.find(id);
        return it == ids.end() ? -1 : it->second;
    }

    std::string_view Keep(std::string s) {
        m_store.push_back(std::move(s));
        return m_store.back();
    }

private:
    std::string m_text;
    std::deque<std::string> m_store;
    std::vector<std::pair<std::string_view, std::string>> m_entities;
    std::string_view m_prefix;
    bool m_sawRoot = false;

    static size_t TagEnd(std::string_view s, size_t i) {
        char quote = 0;
        for (size_t p = i + 1; p < s.size(); ++p) {
            const char c = s[p];
            if (quote != 0) { if (c == quote) quote = 0; }
            else if (c == '"' || c == '\'') quote = c;
            else if (c == '>') return p;
        }
        return s.find('>', i);
    }
    // Only names of SVG itself lose their prefix: "svg:rect" and what the root uses. "sodipodi:namedview" stays.
    std::string_view Local(std::string_view name) const {
        if (!m_prefix.empty() && name.size() > m_prefix.size() && name.substr(0, m_prefix.size()) == m_prefix) return name.substr(m_prefix.size());
        if (name.size() > 4u && name.substr(0, 4) == "svg:") return name.substr(4);
        return name;
    }
    void AddText(int parent, std::string_view text) {
        if (text.empty()) return;
        Node& up = nodes[static_cast<size_t>(parent)];
        Node n;
        n.text = text;
        n.parent = parent;
        n.index = up.last >= 0 ? nodes[static_cast<size_t>(up.last)].index + (nodes[static_cast<size_t>(up.last)].tag.empty() ? 0 : 1) : 1;
        const int id = static_cast<int>(nodes.size());
        if (up.last >= 0) nodes[static_cast<size_t>(up.last)].next = id; else up.first = id;
        up.last = id;
        nodes.push_back(std::move(n));
    }
    void ReadAttributes(std::string_view t, Node& n) {
        size_t p = 0;
        while (p < t.size() && n.attrs.size() < 4096u) {
            while (p < t.size() && IsSpace(t[p])) ++p;
            const size_t s = p;
            while (p < t.size() && t[p] != '=' && !IsSpace(t[p])) ++p;
            std::string_view name = t.substr(s, p - s);
            while (p < t.size() && IsSpace(t[p])) ++p;
            if (p >= t.size() || t[p] != '=') { if (name.empty()) ++p; continue; }
            ++p;
            while (p < t.size() && IsSpace(t[p])) ++p;
            if (p >= t.size()) break;
            std::string_view value;
            if (t[p] == '"' || t[p] == '\'') {
                const size_t e = t.find(t[p], p + 1);
                if (e == std::string_view::npos) break;
                value = t.substr(p + 1, e - p - 1);
                p = e + 1;
            } else {
                const size_t v = p;
                while (p < t.size() && !IsSpace(t[p])) ++p;
                value = t.substr(v, p - v);
            }
            if (name.size() > 5u && name.substr(name.size() - 5u) == ":href") {      // xlink:href, whatever the prefix is
                if (n.Has("href")) continue;
                name = "href";
            } else if (name == "href" && n.Has("href")) {                            // the newer way counts
                for (Attr& a : n.attrs) if (a.name == "href") a.value = Decode(value);
                continue;
            }
            n.attrs.push_back({ name, Decode(value) });
        }
    }
    size_t SkipDocType(std::string_view s, size_t i) {
        size_t p = i + 2;
        char quote = 0;
        int depth = 0;
        const size_t start = i;
        for (; p < s.size(); ++p) {
            const char c = s[p];
            if (quote != 0) { if (c == quote) quote = 0; continue; }
            if (c == '"' || c == '\'') quote = c;
            else if (c == '[') ++depth;
            else if (c == ']') --depth;
            else if (c == '>' && depth <= 0) break;
        }
        const std::string_view body = s.substr(start, p - start);
        size_t e = 0;
        while ((e = body.find("<!ENTITY", e)) != std::string_view::npos && m_entities.size() < 256u) {
            e += 8;
            while (e < body.size() && IsSpace(body[e])) ++e;
            size_t n = e;
            while (n < body.size() && !IsSpace(body[n])) ++n;
            const std::string_view name = body.substr(e, n - e);
            const size_t q = body.find_first_of("\"'>", n);
            if (q == std::string_view::npos || body[q] == '>') continue;
            const size_t q2 = body.find(body[q], q + 1);
            if (q2 == std::string_view::npos) break;
            const std::string_view value = body.substr(q + 1, q2 - q - 1);
            if (value.size() < 65536u) m_entities.emplace_back(name, std::string(value));
            e = q2 + 1;
        }
        return std::min(s.size(), p + 1);
    }
    std::string_view Decode(std::string_view v) {
        if (v.find('&') == std::string_view::npos) return v;
        std::string out;
        out.reserve(v.size());
        for (size_t i = 0; i < v.size();) {
            const size_t semi = v[i] == '&' ? v.find(';', i) : std::string_view::npos;
            if (semi == std::string_view::npos || semi - i > 64u) { out.push_back(v[i++]); continue; }
            const std::string_view name = v.substr(i + 1, semi - i - 1);
            if (!name.empty() && name[0] == '#') {
                uint32_t cp = 0;
                const bool hex = name.size() > 1u && (name[1] == 'x' || name[1] == 'X');
                for (size_t k = hex ? 2u : 1u; k < name.size(); ++k) {
                    const char c = LowerChar(name[k]);
                    const uint32_t d = c >= '0' && c <= '9' ? static_cast<uint32_t>(c - '0') : hex && c >= 'a' && c <= 'f' ? static_cast<uint32_t>(c - 'a' + 10) : 99u;
                    if (d == 99u || cp > 0x110000u) break;
                    cp = cp * (hex ? 16u : 10u) + d;
                }
                if (cp != 0u) AppendUtf8(out, cp);
            } else if (name == "lt") out.push_back('<');
            else if (name == "gt") out.push_back('>');
            else if (name == "amp") out.push_back('&');
            else if (name == "quot") out.push_back('"');
            else if (name == "apos") out.push_back('\'');
            else if (name == "nbsp") AppendUtf8(out, 0xA0u);
            else {
                bool known = false;
                for (const auto& e : m_entities) if (e.first == name) { if (out.size() < 1u << 24) out += e.second; known = true; break; }
                if (!known) { out.push_back(v[i++]); continue; }
            }
            i = semi + 1;
        }
        return Keep(std::move(out));
    }
};

// ---------------------------------------------------------------------------------------------------------------------
// Colours
// ---------------------------------------------------------------------------------------------------------------------
struct NamedColor {
    const char* name;
    uint32_t rgb;
};
inline constexpr NamedColor kNamedColors[] = {
    { "aliceblue", 0xF0F8FF }, { "antiquewhite", 0xFAEBD7 }, { "aqua", 0x00FFFF }, { "aquamarine", 0x7FFFD4 }, { "azure", 0xF0FFFF },
    { "beige", 0xF5F5DC }, { "bisque", 0xFFE4C4 }, { "black", 0x000000 }, { "blanchedalmond", 0xFFEBCD }, { "blue", 0x0000FF },
    { "blueviolet", 0x8A2BE2 }, { "brown", 0xA52A2A }, { "burlywood", 0xDEB887 }, { "cadetblue", 0x5F9EA0 }, { "chartreuse", 0x7FFF00 },
    { "chocolate", 0xD2691E }, { "coral", 0xFF7F50 }, { "cornflowerblue", 0x6495ED }, { "cornsilk", 0xFFF8DC }, { "crimson", 0xDC143C },
    { "cyan", 0x00FFFF }, { "darkblue", 0x00008B }, { "darkcyan", 0x008B8B }, { "darkgoldenrod", 0xB8860B }, { "darkgray", 0xA9A9A9 },
    { "darkgreen", 0x006400 }, { "darkgrey", 0xA9A9A9 }, { "darkkhaki", 0xBDB76B }, { "darkmagenta", 0x8B008B }, { "darkolivegreen", 0x556B2F },
    { "darkorange", 0xFF8C00 }, { "darkorchid", 0x9932CC }, { "darkred", 0x8B0000 }, { "darksalmon", 0xE9967A }, { "darkseagreen", 0x8FBC8F },
    { "darkslateblue", 0x483D8B }, { "darkslategray", 0x2F4F4F }, { "darkslategrey", 0x2F4F4F }, { "darkturquoise", 0x00CED1 }, { "darkviolet", 0x9400D3 },
    { "deeppink", 0xFF1493 }, { "deepskyblue", 0x00BFFF }, { "dimgray", 0x696969 }, { "dimgrey", 0x696969 }, { "dodgerblue", 0x1E90FF },
    { "firebrick", 0xB22222 }, { "floralwhite", 0xFFFAF0 }, { "forestgreen", 0x228B22 }, { "fuchsia", 0xFF00FF }, { "gainsboro", 0xDCDCDC },
    { "ghostwhite", 0xF8F8FF }, { "gold", 0xFFD700 }, { "goldenrod", 0xDAA520 }, { "gray", 0x808080 }, { "green", 0x008000 },
    { "greenyellow", 0xADFF2F }, { "grey", 0x808080 }, { "honeydew", 0xF0FFF0 }, { "hotpink", 0xFF69B4 }, { "indianred", 0xCD5C5C },
    { "indigo", 0x4B0082 }, { "ivory", 0xFFFFF0 }, { "khaki", 0xF0E68C }, { "lavender", 0xE6E6FA }, { "lavenderblush", 0xFFF0F5 },
    { "lawngreen", 0x7CFC00 }, { "lemonchiffon", 0xFFFACD }, { "lightblue", 0xADD8E6 }, { "lightcoral", 0xF08080 }, { "lightcyan", 0xE0FFFF },
    { "lightgoldenrodyellow", 0xFAFAD2 }, { "lightgray", 0xD3D3D3 }, { "lightgreen", 0x90EE90 }, { "lightgrey", 0xD3D3D3 }, { "lightpink", 0xFFB6C1 },
    { "lightsalmon", 0xFFA07A }, { "lightseagreen", 0x20B2AA }, { "lightskyblue", 0x87CEFA }, { "lightslategray", 0x778899 }, { "lightslategrey", 0x778899 },
    { "lightsteelblue", 0xB0C4DE }, { "lightyellow", 0xFFFFE0 }, { "lime", 0x00FF00 }, { "limegreen", 0x32CD32 }, { "linen", 0xFAF0E6 },
    { "magenta", 0xFF00FF }, { "maroon", 0x800000 }, { "mediumaquamarine", 0x66CDAA }, { "mediumblue", 0x0000CD }, { "mediumorchid", 0xBA55D3 },
    { "mediumpurple", 0x9370DB }, { "mediumseagreen", 0x3CB371 }, { "mediumslateblue", 0x7B68EE }, { "mediumspringgreen", 0x00FA9A }, { "mediumturquoise", 0x48D1CC },
    { "mediumvioletred", 0xC71585 }, { "midnightblue", 0x191970 }, { "mintcream", 0xF5FFFA }, { "mistyrose", 0xFFE4E1 }, { "moccasin", 0xFFE4B5 },
    { "navajowhite", 0xFFDEAD }, { "navy", 0x000080 }, { "oldlace", 0xFDF5E6 }, { "olive", 0x808000 }, { "olivedrab", 0x6B8E23 },
    { "orange", 0xFFA500 }, { "orangered", 0xFF4500 }, { "orchid", 0xDA70D6 }, { "palegoldenrod", 0xEEE8AA }, { "palegreen", 0x98FB98 },
    { "paleturquoise", 0xAFEEEE }, { "palevioletred", 0xDB7093 }, { "papayawhip", 0xFFEFD5 }, { "peachpuff", 0xFFDAB9 }, { "peru", 0xCD853F },
    { "pink", 0xFFC0CB }, { "plum", 0xDDA0DD }, { "powderblue", 0xB0E0E6 }, { "purple", 0x800080 }, { "rebeccapurple", 0x663399 },
    { "red", 0xFF0000 }, { "rosybrown", 0xBC8F8F }, { "royalblue", 0x4169E1 }, { "saddlebrown", 0x8B4513 }, { "salmon", 0xFA8072 },
    { "sandybrown", 0xF4A460 }, { "seagreen", 0x2E8B57 }, { "seashell", 0xFFF5EE }, { "sienna", 0xA0522D }, { "silver", 0xC0C0C0 },
    { "skyblue", 0x87CEEB }, { "slateblue", 0x6A5ACD }, { "slategray", 0x708090 }, { "slategrey", 0x708090 }, { "snow", 0xFFFAFA },
    { "springgreen", 0x00FF7F }, { "steelblue", 0x4682B4 }, { "tan", 0xD2B48C }, { "teal", 0x008080 }, { "thistle", 0xD8BFD8 },
    { "tomato", 0xFF6347 }, { "turquoise", 0x40E0D0 }, { "violet", 0xEE82EE }, { "wheat", 0xF5DEB3 }, { "white", 0xFFFFFF },
    { "whitesmoke", 0xF5F5F5 }, { "yellow", 0xFFFF00 }, { "yellowgreen", 0x9ACD32 },
};

inline Color HslColor(double h, double s, double l, double a) {
    h = std::fmod(h, 360.0);
    if (h < 0.0) h += 360.0;
    s = std::clamp(s, 0.0, 1.0);
    l = std::clamp(l, 0.0, 1.0);
    const auto f = [&](double n) {
        const double k = std::fmod(n + h / 30.0, 12.0);
        return l - s * std::min(l, 1.0 - l) * std::max(-1.0, std::min({ k - 3.0, 9.0 - k, 1.0 }));
    };
    const auto b = [](double v) { return static_cast<uint8_t>(std::clamp(v, 0.0, 1.0) * 255.0 + 0.5); };
    return { b(f(0.0)), b(f(8.0)), b(f(4.0)), b(a) };
}

// Not for "none" and "currentColor", which the callers look at first
inline bool ParseColor(std::string_view s, Color& out) {
    s = Trim(s);
    if (s.empty()) return false;
    if (s[0] == '#') {
        uint32_t v[8] = {};
        size_t n = 0;
        for (size_t i = 1; i < s.size() && n < 8u; ++i, ++n) {
            const char c = LowerChar(s[i]);
            if (c >= '0' && c <= '9') v[n] = static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v[n] = static_cast<uint32_t>(c - 'a' + 10);
            else break;
        }
        if (n + 1u != s.size() && !(n + 1u < s.size() && IsSpace(s[n + 1u]))) return false;
        if (n == 3u || n == 4u) {
            out = { static_cast<uint8_t>(v[0] * 17u), static_cast<uint8_t>(v[1] * 17u), static_cast<uint8_t>(v[2] * 17u), static_cast<uint8_t>(n == 4u ? v[3] * 17u : 255u) };
            return true;
        }
        if (n == 6u || n == 8u) {
            out = { static_cast<uint8_t>(v[0] * 16u + v[1]), static_cast<uint8_t>(v[2] * 16u + v[3]), static_cast<uint8_t>(v[4] * 16u + v[5]),
                    static_cast<uint8_t>(n == 8u ? v[6] * 16u + v[7] : 255u) };
            return true;
        }
        return false;
    }
    const size_t lp = s.find('(');
    if (lp != std::string_view::npos && StartsWith(s, "light-dark")) {       // the one for light pages
        size_t e = lp + 1;
        for (int depth = 0; e < s.size() && (depth > 0 || s[e] != ','); ++e) { if (s[e] == '(') ++depth; else if (s[e] == ')') --depth; }
        return ParseColor(s.substr(lp + 1, e - lp - 1), out);
    }
    if (lp != std::string_view::npos) {
        const size_t rp = s.find(')', lp);
        const std::string_view args = s.substr(lp + 1, (rp == std::string_view::npos ? s.size() : rp) - lp - 1);
        double v[4] = { 0.0, 0.0, 0.0, 1.0 };
        bool pct[4] = {};
        int n = 0;
        for (size_t i = 0; i < args.size() && n < 4;) {
            while (i < args.size() && (IsSpace(args[i]) || args[i] == ',' || args[i] == '/')) ++i;
            if (i >= args.size()) break;
            if (!ReadNumber(args, i, v[n])) return false;
            if (i < args.size() && args[i] == '%') { pct[n] = true; ++i; }
            while (i < args.size() && LowerChar(args[i]) >= 'a' && LowerChar(args[i]) <= 'z') ++i;       // "deg"
            ++n;
        }
        if (n < 3) return false;
        const double a = std::clamp(pct[3] ? v[3] / 100.0 : v[3], 0.0, 1.0);
        if (StartsWith(s, "rgb")) {
            const auto b = [&](int k) { return static_cast<uint8_t>(std::clamp(pct[k] ? v[k] * 2.55 : v[k], 0.0, 255.0) + 0.5); };
            out = { b(0), b(1), b(2), static_cast<uint8_t>(a * 255.0 + 0.5) };
            return true;
        }
        if (StartsWith(s, "hsl")) {
            out = HslColor(v[0], v[1] / 100.0, v[2] / 100.0, a);
            return true;
        }
        return false;
    }
    if (SameText(s, "transparent")) { out = { 0, 0, 0, 0 }; return true; }
    for (const NamedColor& c : kNamedColors) {
        if (SameText(s, c.name)) {
            out = { static_cast<uint8_t>(c.rgb >> 16), static_cast<uint8_t>(c.rgb >> 8), static_cast<uint8_t>(c.rgb), 255 };
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------------------------------------------------
// Transforms and paths
// ---------------------------------------------------------------------------------------------------------------------
inline Mat ParseTransform(std::string_view s) {
    Mat total;
    size_t i = 0;
    while (i < s.size()) {
        SkipSeparators(s, i);
        const size_t lp = s.find('(', i);
        if (lp == std::string_view::npos) break;
        const std::string_view fn = Trim(s.substr(i, lp - i));
        const size_t rp = s.find(')', lp);
        if (rp == std::string_view::npos) break;
        const std::string_view args = s.substr(lp + 1, rp - lp - 1);
        i = rp + 1;
        double v[6] = {};
        int n = 0;
        for (size_t p = 0; n < 6;) {
            SkipSeparators(args, p);
            if (p >= args.size() || !ReadNumber(args, p, v[n])) break;
            const size_t u = p;
            while (p < args.size() && !IsSpace(args[p]) && args[p] != ',' && args[p] != '-' && args[p] != '+' && args[p] != '.' && !(args[p] >= '0' && args[p] <= '9')) ++p;
            const std::string_view unit = args.substr(u, p - u);
            if (SameText(unit, "rad")) v[n] *= 180.0 / 3.14159265358979323846;
            else if (SameText(unit, "turn")) v[n] *= 360.0;
            else if (SameText(unit, "grad")) v[n] *= 0.9;
            else if (SameText(unit, "mm")) v[n] *= 96.0 / 25.4;
            else if (SameText(unit, "pt")) v[n] *= 4.0 / 3.0;
            ++n;
        }
        constexpr double kRad = 3.14159265358979323846 / 180.0;
        Mat m;
        if (SameText(fn, "matrix") && n == 6) m = { v[0], v[1], v[2], v[3], v[4], v[5] };
        else if (SameText(fn, "translate") && n >= 1) m = Mat::Translate(v[0], n > 1 ? v[1] : 0.0);
        else if (SameText(fn, "translateX") && n >= 1) m = Mat::Translate(v[0], 0.0);
        else if (SameText(fn, "translateY") && n >= 1) m = Mat::Translate(0.0, v[0]);
        else if (SameText(fn, "scale") && n >= 1) m = Mat::Scaling(v[0], n > 1 ? v[1] : v[0]);
        else if (SameText(fn, "scaleX") && n >= 1) m = Mat::Scaling(v[0], 1.0);
        else if (SameText(fn, "scaleY") && n >= 1) m = Mat::Scaling(1.0, v[0]);
        else if (SameText(fn, "rotate") && n >= 1) {
            m = Mat::Rotate(v[0] * kRad);
            if (n >= 3) m = Mat::Translate(v[1], v[2]) * m * Mat::Translate(-v[1], -v[2]);
        } else if (SameText(fn, "skewX") && n >= 1) m.c = std::tan(v[0] * kRad);
        else if (SameText(fn, "skewY") && n >= 1) m.b = std::tan(v[0] * kRad);
        else if (SameText(fn, "skew") && n >= 1) { m.c = std::tan(v[0] * kRad); m.b = n > 1 ? std::tan(v[1] * kRad) : 0.0; }
        total = total * m;
    }
    return total;
}

// Draws as far as the data is right, as SVG asks for
inline void ParsePathData(std::string_view d, Path& out) {
    size_t i = 0;
    char cmd = 0, prev = 0;
    Pt cur, start, ctrl;
    bool begun = false;
    const auto num = [&](double& v) {
        SkipSeparators(d, i);
        return i < d.size() && ReadNumber(d, i, v);
    };
    const auto flag = [&](bool& v) {
        SkipSeparators(d, i);
        if (i >= d.size() || (d[i] != '0' && d[i] != '1')) return false;
        v = d[i++] == '1';
        return true;
    };
    const auto move = [&](double x, double y) { out.MoveTo(x, y); cur = start = { x, y }; begun = true; };
    while (i < d.size()) {
        SkipSeparators(d, i);
        if (i >= d.size()) break;
        const char c = d[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) { cmd = c; ++i; }
        else if (cmd == 0 || cmd == 'z' || cmd == 'Z') return;
        const bool rel = cmd >= 'a';
        const char op = rel ? static_cast<char>(cmd - 32) : cmd;
        const double bx = rel ? cur.x : 0.0, by = rel ? cur.y : 0.0;
        if (op != 'M' && !begun) return;
        double x = 0.0, y = 0.0, x1 = 0.0, y1 = 0.0, x2 = 0.0, y2 = 0.0;
        switch (op) {
        case 'M':
            if (!num(x) || !num(y)) return;
            move(bx + x, by + y);
            cmd = rel ? 'l' : 'L';
            break;
        case 'L':
            if (!num(x) || !num(y)) return;
            cur = { bx + x, by + y };
            out.LineTo(cur.x, cur.y);
            break;
        case 'H':
            if (!num(x)) return;
            cur.x = bx + x;
            out.LineTo(cur.x, cur.y);
            break;
        case 'V':
            if (!num(y)) return;
            cur.y = by + y;
            out.LineTo(cur.x, cur.y);
            break;
        case 'C':
            if (!num(x1) || !num(y1) || !num(x2) || !num(y2) || !num(x) || !num(y)) return;
            out.CubicTo(bx + x1, by + y1, bx + x2, by + y2, bx + x, by + y);
            ctrl = { bx + x2, by + y2 };
            cur = { bx + x, by + y };
            break;
        case 'S': {
            if (!num(x2) || !num(y2) || !num(x) || !num(y)) return;
            const Pt c1 = prev == 'C' || prev == 'S' ? Pt{ 2.0 * cur.x - ctrl.x, 2.0 * cur.y - ctrl.y } : cur;
            out.CubicTo(c1.x, c1.y, bx + x2, by + y2, bx + x, by + y);
            ctrl = { bx + x2, by + y2 };
            cur = { bx + x, by + y };
            break;
        }
        case 'Q':
            if (!num(x1) || !num(y1) || !num(x) || !num(y)) return;
            out.QuadTo(bx + x1, by + y1, bx + x, by + y);
            ctrl = { bx + x1, by + y1 };
            cur = { bx + x, by + y };
            break;
        case 'T': {
            if (!num(x) || !num(y)) return;
            ctrl = prev == 'Q' || prev == 'T' ? Pt{ 2.0 * cur.x - ctrl.x, 2.0 * cur.y - ctrl.y } : cur;
            out.QuadTo(ctrl.x, ctrl.y, bx + x, by + y);
            cur = { bx + x, by + y };
            break;
        }
        case 'A': {
            double rot = 0.0;
            bool large = false, sweep = false;
            if (!num(x1) || !num(y1) || !num(rot) || !flag(large) || !flag(sweep) || !num(x) || !num(y)) return;
            out.ArcTo(x1, y1, rot, large, sweep, bx + x, by + y);
            cur = { bx + x, by + y };
            break;
        }
        case 'Z':
            out.Close();
            cur = start;
            break;
        default:
            return;
        }
        prev = op;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// CSS
// ---------------------------------------------------------------------------------------------------------------------
struct Declaration {
    std::string_view name, value;
    bool important = false;
};

class StyleSheet {
public:
    void Add(std::string_view css, Tree& tree) {
        const std::string clean = StripComments(css);
        ParseBlock(tree.Keep(clean), 0);
    }
    bool Empty() const { return m_rules.empty(); }

    // Declarations for the element, weakest first
    void Match(const Tree& tree, int node, std::vector<Declaration>& out) const {
        if (m_rules.empty()) return;
        const Node& n = tree.At(node);
        std::vector<int> hits;
        const auto take = [&](const std::unordered_map<std::string_view, std::vector<int>>& map, std::string_view key) {
            const auto it = map.find(key);
            if (it == map.end()) return;
            for (int r : it->second) if (Matches(tree, node, m_rules[static_cast<size_t>(r)].parts, 0)) hits.push_back(r);
        };
        for (int r : m_any) if (Matches(tree, node, m_rules[static_cast<size_t>(r)].parts, 0)) hits.push_back(r);
        take(m_byTag, n.tag);
        const std::string_view id = n.Get("id");
        if (!id.empty()) take(m_byId, id);
        ForEachClass(n.Get("class"), [&](std::string_view c) { take(m_byClass, c); return true; });
        std::sort(hits.begin(), hits.end(), [&](int a, int b) {
            const Rule& x = m_rules[static_cast<size_t>(a)];
            const Rule& y = m_rules[static_cast<size_t>(b)];
            return x.weight != y.weight ? x.weight < y.weight : a < b;
        });
        hits.erase(std::unique(hits.begin(), hits.end()), hits.end());
        for (int r : hits) {
            const Rule& rule = m_rules[static_cast<size_t>(r)];
            out.insert(out.end(), m_decls.begin() + rule.first, m_decls.begin() + rule.last);
        }
    }

    static void ParseDeclarations(std::string_view body, std::vector<Declaration>& out) {
        size_t i = 0;
        while (i < body.size()) {
            size_t e = i;
            char quote = 0;
            int depth = 0;
            for (; e < body.size(); ++e) {
                const char c = body[e];
                if (quote != 0) { if (c == quote) quote = 0; }
                else if (c == '"' || c == '\'') quote = c;
                else if (c == '(') ++depth;
                else if (c == ')') --depth;
                else if (c == ';' && depth <= 0) break;
            }
            const std::string_view item = Trim(body.substr(i, e - i));
            i = e + 1;
            const size_t colon = item.find(':');
            if (colon == std::string_view::npos) continue;
            Declaration d;
            d.name = Trim(item.substr(0, colon));
            d.value = Trim(item.substr(colon + 1));
            const size_t bang = d.value.rfind('!');
            if (bang != std::string_view::npos && SameText(Trim(d.value.substr(bang + 1)), "important")) {
                d.important = true;
                d.value = Trim(d.value.substr(0, bang));
            }
            if (!d.name.empty() && !d.value.empty()) out.push_back(d);
        }
    }

private:
    struct Compound {
        std::string_view tag, id;
        std::vector<std::string_view> classes;
        std::vector<Attr> attrs;             // name only: has to be there
        std::vector<char> attrOps;
        int nthA = 0, nthB = 0;
        bool nth = false, lastChild = false, root = false, never = false;
        char combinator = ' ';               // towards the part left of it
    };
    struct Rule {
        std::vector<Compound> parts;         // right to left
        int weight = 0;
        size_t first = 0, last = 0;
    };
    std::vector<Rule> m_rules;
    std::vector<Declaration> m_decls;
    std::unordered_map<std::string_view, std::vector<int>> m_byTag, m_byId, m_byClass;
    std::vector<int> m_any;

    static std::string StripComments(std::string_view s) {
        std::string r;
        r.reserve(s.size());
        for (size_t i = 0; i < s.size();) {
            if (s[i] == '/' && i + 1 < s.size() && s[i + 1] == '*') {
                const size_t e = s.find("*/", i + 2);
                if (e == std::string_view::npos) break;
                i = e + 2;
            } else if (s.compare(i, 4, "<!--") == 0) {
                i += 4;
            } else if (s.compare(i, 3, "-->") == 0) {
                i += 3;
            } else {
                r.push_back(s[i++]);
            }
        }
        return r;
    }
    template <class Fn>
    static void ForEachClass(std::string_view list, Fn&& fn) {
        size_t i = 0;
        while (i < list.size()) {
            while (i < list.size() && IsSpace(list[i])) ++i;
            const size_t s = i;
            while (i < list.size() && !IsSpace(list[i])) ++i;
            if (i > s && !fn(list.substr(s, i - s))) return;
        }
    }
    void ParseBlock(std::string_view s, int depth) {
        size_t i = 0;
        while (i < s.size() && m_rules.size() < 100000u) {
            const size_t lb = s.find('{', i), semi = s.find(';', i);
            if (semi != std::string_view::npos && semi < lb && Trim(s.substr(i, semi - i)).substr(0, 1) == "@") { i = semi + 1; continue; }     // @import
            if (lb == std::string_view::npos) break;
            size_t e = lb + 1;
            int open = 1;
            for (; e < s.size() && open > 0; ++e) { if (s[e] == '{') ++open; else if (s[e] == '}') --open; }
            const std::string_view head = Trim(s.substr(i, lb - i));
            const std::string_view body = s.substr(lb + 1, (open == 0 ? e - 1 : e) - lb - 1);
            i = e;
            if (!head.empty() && head[0] == '@') {
                const bool applies = StartsWith(head, "@media") && head.find("dark") == std::string_view::npos && head.find("print") == std::string_view::npos &&
                    head.find("max-width") == std::string_view::npos;
                if ((applies || StartsWith(head, "@supports")) && depth < 4) ParseBlock(body, depth + 1);
                continue;
            }
            const size_t first = m_decls.size();
            ParseDeclarations(body, m_decls);
            if (m_decls.size() == first) continue;
            size_t p = 0;
            while (p <= head.size()) {
                size_t comma = head.find(',', p);
                if (comma == std::string_view::npos) comma = head.size();
                AddSelector(Trim(head.substr(p, comma - p)), first, m_decls.size());
                p = comma + 1;
            }
        }
    }
    void AddSelector(std::string_view s, size_t first, size_t last) {
        if (s.empty()) return;
        std::vector<Compound> parts;
        char combinator = ' ';
        size_t i = 0;
        int weight = 0;
        while (i < s.size() && parts.size() < 32u) {
            bool space = false;
            while (i < s.size() && (IsSpace(s[i]) || s[i] == '>' || s[i] == '+' || s[i] == '~')) {
                if (!IsSpace(s[i])) combinator = s[i]; else space = true;
                ++i;
            }
            (void)space;
            if (i >= s.size()) break;
            Compound c;
            c.combinator = combinator;
            combinator = ' ';
            const size_t begin = i;
            while (i < s.size() && !IsSpace(s[i]) && s[i] != '>' && s[i] != '+' && s[i] != '~') {
                const char k = s[i];
                size_t e = i + 1;
                if (k == '[') {
                    e = s.find(']', i);
                    if (e == std::string_view::npos) return;
                    const std::string_view in = s.substr(i + 1, e - i - 1);
                    const size_t eq = in.find('=');
                    Attr a;
                    char op = 0;
                    if (eq == std::string_view::npos) {
                        a.name = Trim(in);
                    } else {
                        op = '=';
                        size_t ne = eq;
                        if (ne > 0 && (in[ne - 1] == '^' || in[ne - 1] == '$' || in[ne - 1] == '*' || in[ne - 1] == '~' || in[ne - 1] == '|')) op = in[--ne];
                        a.name = Trim(in.substr(0, ne));
                        a.value = Trim(in.substr(eq + 1));
                        if (a.value.size() >= 2u && (a.value[0] == '"' || a.value[0] == '\'')) a.value = a.value.substr(1, a.value.size() - 2u);
                    }
                    c.attrs.push_back(a);
                    c.attrOps.push_back(op);
                    weight += 1000;
                    i = e + 1;
                    continue;
                }
                if (k == ':') {
                    while (e < s.size() && (s[e] == ':' || s[e] == '-' || (LowerChar(s[e]) >= 'a' && LowerChar(s[e]) <= 'z'))) ++e;
                    const std::string_view name = s.substr(i + 1, e - i - 1);
                    std::string_view arg;
                    if (e < s.size() && s[e] == '(') {
                        const size_t rp = s.find(')', e);
                        if (rp == std::string_view::npos) return;
                        arg = Trim(s.substr(e + 1, rp - e - 1));
                        e = rp + 1;
                    }
                    if (name == "first-child") { c.nth = true; c.nthB = 1; }
                    else if (name == "last-child") c.lastChild = true;
                    else if (name == "root") c.root = true;
                    else if (name == "nth-child") { c.nth = true; ParseNth(arg, c); }
                    else c.never = true;                          // ":hover" and what else is not known
                    weight += 1000;
                    i = e;
                    continue;
                }
                while (e < s.size() && !IsSpace(s[e]) && s[e] != '.' && s[e] != '#' && s[e] != '[' && s[e] != ':' && s[e] != '>' && s[e] != '+' && s[e] != '~') ++e;
                const std::string_view word = s.substr(i, e - i);
                if (k == '.') { c.classes.push_back(word.substr(1)); weight += 1000; }
                else if (k == '#') { c.id = word.substr(1); weight += 1000000; }
                else if (word != "*") {
                    const size_t bar = word.find('|');            // svg|rect
                    c.tag = bar == std::string_view::npos ? word : word.substr(bar + 1);
                    weight += 1;
                }
                i = e;
            }
            if (i == begin) return;
            parts.push_back(std::move(c));
        }
        if (parts.empty()) return;
        // `combinator` was stored with the right one of two parts, which is where the walk to the left needs it
        std::reverse(parts.begin(), parts.end());
        Rule r;
        r.parts = std::move(parts);
        r.weight = weight;
        r.first = first;
        r.last = last;
        const int id = static_cast<int>(m_rules.size());
        const Compound& key = r.parts[0];
        if (!key.id.empty()) m_byId[key.id].push_back(id);
        else if (!key.classes.empty()) m_byClass[key.classes[0]].push_back(id);
        else if (!key.tag.empty()) m_byTag[key.tag].push_back(id);
        else m_any.push_back(id);
        m_rules.push_back(std::move(r));
    }
    static void ParseNth(std::string_view s, Compound& c) {
        if (s == "odd") { c.nthA = 2; c.nthB = 1; return; }
        if (s == "even") { c.nthA = 2; c.nthB = 0; return; }
        const size_t n = s.find('n');
        double v = 0.0;
        size_t i = 0;
        if (n == std::string_view::npos) { if (ReadNumber(s, i, v)) c.nthB = static_cast<int>(std::clamp(v, -1e6, 1e6)); return; }
        const std::string_view a = Trim(s.substr(0, n));
        if (a.empty() || a == "+") c.nthA = 1; else if (a == "-") c.nthA = -1; else if (ReadNumber(a, i, v)) c.nthA = static_cast<int>(std::clamp(v, -1e6, 1e6));
        std::string rest;
        for (char ch : s.substr(n + 1)) if (!IsSpace(ch)) rest.push_back(ch);
        i = 0;
        if (ReadNumber(rest, i, v)) c.nthB = static_cast<int>(std::clamp(v, -1e6, 1e6));
    }
    static bool Fits(const Tree& tree, int node, const Compound& c) {
        const Node& n = tree.At(node);
        if (c.never || n.tag.empty()) return false;
        if (!c.tag.empty() && !SameText(c.tag, n.tag)) return false;
        if (!c.id.empty() && n.Get("id") != c.id) return false;
        for (std::string_view want : c.classes) {
            bool found = false;
            ForEachClass(n.Get("class"), [&](std::string_view k) { found = k == want; return !found; });
            if (!found) return false;
        }
        for (size_t i = 0; i < c.attrs.size(); ++i) {
            const Attr& a = c.attrs[i];
            if (!n.Has(a.name)) return false;
            const std::string_view v = n.Get(a.name);
            switch (c.attrOps[i]) {
            case '=': if (v != a.value) return false; break;
            case '^': if (v.substr(0, a.value.size()) != a.value) return false; break;
            case '$': if (v.size() < a.value.size() || v.substr(v.size() - a.value.size()) != a.value) return false; break;
            case '*': if (v.find(a.value) == std::string_view::npos) return false; break;
            case '~': {
                bool found = false;
                ForEachClass(v, [&](std::string_view k) { found = k == a.value; return !found; });
                if (!found) return false;
                break;
            }
            case '|': if (v != a.value && v.substr(0, a.value.size() + 1u) != std::string(a.value) + "-") return false; break;
            default: break;
            }
        }
        if (c.root && n.parent != 0) return false;
        if (c.lastChild) {
            for (int k = n.next; k >= 0; k = tree.At(k).next) if (!tree.At(k).tag.empty()) return false;
        }
        if (c.nth) {
            const int d = n.index - c.nthB;
            if (c.nthA == 0 ? d != 0 : (d % c.nthA != 0 || d / c.nthA < 0)) return false;
        }
        return true;
    }
    static bool Matches(const Tree& tree, int node, const std::vector<Compound>& parts, size_t at) {
        if (!Fits(tree, node, parts[at])) return false;
        if (at + 1u >= parts.size()) return true;
        const Node& n = tree.At(node);
        switch (parts[at].combinator) {
        case '>':
            return n.parent > 0 && Matches(tree, n.parent, parts, at + 1u);
        case '+':
        case '~': {
            int before = -1;
            for (int k = tree.At(n.parent).first; k >= 0 && k != node; k = tree.At(k).next) {
                if (tree.At(k).tag.empty()) continue;
                before = k;
                if (parts[at].combinator == '~' && Matches(tree, k, parts, at + 1u)) return true;
            }
            return parts[at].combinator == '+' && before >= 0 && Matches(tree, before, parts, at + 1u);
        }
        default:
            for (int k = n.parent; k > 0; k = tree.At(k).parent) if (Matches(tree, k, parts, at + 1u)) return true;
            return false;
        }
    }
};

// ---------------------------------------------------------------------------------------------------------------------
// The computed style of an element
// ---------------------------------------------------------------------------------------------------------------------
struct PaintSpec {
    enum Kind : uint8_t { None, Solid, Current, Url, ContextFill, ContextStroke } kind = None;
    Color color;                          // Solid, or what to use when the url leads nowhere
    Kind fallback = None;
    std::string_view url;                 // the id
};

struct Style {
    // Inherited
    PaintSpec fill{ PaintSpec::Solid, { 0, 0, 0, 255 }, PaintSpec::None, {} };
    PaintSpec stroke;
    Color color{ 0, 0, 0, 255 };
    double fillOpacity = 1.0, strokeOpacity = 1.0;
    double strokeWidth = 1.0;
    Vector::StrokeStyle::Cap cap = Vector::StrokeStyle::Butt;
    Vector::StrokeStyle::Join join = Vector::StrokeStyle::Miter;
    double miterLimit = 4.0, dashOffset = 0.0;
    std::shared_ptr<const std::vector<double>> dash;
    bool evenOdd = false, clipEvenOdd = false, visible = true, crisp = false, strokeFirst = false, pixelated = false;
    std::string_view markerStart, markerMid, markerEnd;
    std::shared_ptr<const std::vector<std::wstring>> families;
    double fontSize = 16.0, letterSpacing = 0.0, wordSpacing = 0.0;
    double lineHeight = 0.0;              // 0: normal; otherwise a multiple of the font size
    int weight = 400;
    bool italic = false, preserveSpace = false, noWrap = false, linearFilters = true;
    enum Anchor : uint8_t { Start, Middle, End } anchor = Start, align = Start;
    enum Baseline : uint8_t { Auto, Central, MiddleX, Hanging, Before, After, Mathematical } baseline = Auto;
    std::shared_ptr<const std::map<std::string, std::string>> vars;
    bool underline = false, overline = false, strike = false;

    // Of this element only
    double opacity = 1.0;
    std::string_view clipPath, mask, filter, transform, transformOrigin;
    bool fillBox = false, nonScaling = false, shown = true, overflow = false, animated = false;
    Vector::Blend blend = Vector::Blend::Normal;
    double baselineShift = 0.0;
    std::string_view background;
    bool block = false, inlined = false;
    // Boxes of HTML inside of foreignObject
    bool flex = false, column = false;
    Anchor across = Start, along = Start; // align-items and justify-content
    double boxW = -1.0, boxH = -1.0, padLeft = 0.0, padTop = 0.0, marginLeft = 0.0, marginTop = 0.0, marginBottom = 0.0;

    Style Child() const {
        Style s = *this;
        s.opacity = 1.0;
        s.clipPath = s.mask = s.filter = s.transform = s.transformOrigin = s.background = {};
        s.fillBox = s.nonScaling = s.overflow = s.animated = s.block = s.inlined = s.flex = s.column = false;
        s.across = s.along = Start;
        s.boxW = s.boxH = -1.0;
        s.padLeft = s.padTop = s.marginLeft = s.marginTop = s.marginBottom = 0.0;
        s.shown = true;
        s.blend = Vector::Blend::Normal;
        return s;
    }
};

inline std::string_view UrlId(std::string_view v, std::string_view* rest = nullptr) {       // url("#name") more
    v = Trim(v);
    if (!StartsWith(v, "url(")) return {};
    const size_t rp = v.find(')');
    if (rp == std::string_view::npos) return {};
    if (rest) *rest = Trim(v.substr(rp + 1));
    std::string_view in = Trim(v.substr(4, rp - 4));
    if (in.size() >= 2u && (in[0] == '"' || in[0] == '\'')) in = in.substr(1, in.size() - 2u);
    const size_t hash = in.find('#');
    return hash == std::string_view::npos ? std::string_view{} : in.substr(hash + 1);
}

} // namespace Formats::DetailSvg
