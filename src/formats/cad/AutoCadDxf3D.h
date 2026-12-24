#pragma once
// AutoCadDxf3D.h - 3D drawings in AutoCAD's exchange format, text and binary (.dxf).
//   Surfaces:   3DFACE, SOLID, TRACE, polyface meshes, M x N polygon meshes (also closed and smoothed ones), MESH
//   Solids:     3DSOLID, BODY, REGION and the surface entities through their ACIS data, which is ciphered SAT text in
//               the entity itself or, since AutoCAD 2013, binary SAB in the ACDSDATA section
//   Extrusions: lines, polylines, circles, arcs and solids with a thickness; polylines with a width become walls
//   Blocks:     nested, with base point, scale, turn, extrusion direction, rows and columns
//   Lines:      drawn as thin rods in a drawing without surfaces, or next to its surfaces
// Switched-off and frozen layers and the paper space are left out. The file is read group by group, not as a whole.
#include "../common/MeshFormatCommon.h"

namespace Formats {
namespace DwgDxfDetail {

inline bool IsBinaryDxfHeader(const uint8_t* data, size_t size) {
    return data && size >= 24 && std::memcmp(data, "AutoCAD Binary DXF\r\n\x1A\x00", 22) == 0;
}

// What stands behind a group code in a binary file
enum class DxfValue { Text, Double, Int16, Int32, Int64, Bool, Chunk, Unknown };

inline DxfValue DxfGroupValue(int gc) {
    if (gc < 0) return DxfValue::Unknown;
    if (gc <= 9) return DxfValue::Text;
    if (gc <= 59) return DxfValue::Double;
    if (gc <= 79) return DxfValue::Int16;
    if (gc <= 89) return DxfValue::Unknown;
    if (gc <= 99) return DxfValue::Int32;
    if (gc >= 110 && gc <= 149) return DxfValue::Double;
    if (gc >= 160 && gc <= 169) return DxfValue::Int64;
    if (gc >= 170 && gc <= 179) return DxfValue::Int16;
    if (gc >= 210 && gc <= 239) return DxfValue::Double;
    if (gc >= 270 && gc <= 289) return DxfValue::Int16;
    if (gc >= 290 && gc <= 299) return DxfValue::Bool;
    if (gc >= 310 && gc <= 319) return DxfValue::Chunk;
    if (gc >= 370 && gc <= 389) return DxfValue::Int16;
    if (gc >= 400 && gc <= 409) return DxfValue::Int16;
    if (gc >= 420 && gc <= 429) return DxfValue::Int32;
    if (gc >= 440 && gc <= 459) return DxfValue::Int32;
    if (gc >= 460 && gc <= 469) return DxfValue::Double;
    if (gc == 1004) return DxfValue::Chunk;
    if (gc >= 1010 && gc <= 1059) return DxfValue::Double;
    if (gc >= 1060 && gc <= 1070) return DxfValue::Int16;
    if (gc == 1071) return DxfValue::Int32;
    return DxfValue::Text;
}

// Walks over the groups; the current one is in code and the value functions. Stops at a group that makes no sense.
class DxfReader {
public:
    DxfReader(const uint8_t* data, size_t size) : m_data(data), m_size(size), m_binary(IsBinaryDxfHeader(data, size)) {
        if (m_binary) {
            // since R13 codes are two bytes: 00 00 "SECTION"; before, one: 00 "SECTION"
            m_wide = data[22] == 0u && data[23] == 0u;
            m_pos = 22u;
        } else if (size >= 3 && data[0] == 0xEFu && data[1] == 0xBBu && data[2] == 0xBFu) {
            m_pos = 3u;
        }
        Next();
    }

    int code = -1;                                          // -1: no more groups

    bool Good() const { return code >= 0; }
    bool Binary() const { return m_binary; }
    bool Is(std::string_view name) const { return code == 0 && Text() == name; }
    std::string_view Raw() const { return m_text; }         // with its spaces
    std::string_view Text() const {
        std::string_view t = m_text;
        while (!t.empty() && (t.back() == ' ' || t.back() == '\t')) t.remove_suffix(1);
        while (!t.empty() && (t.front() == ' ' || t.front() == '\t')) t.remove_prefix(1);
        return t;
    }
    double Number() const {
        if (m_binary) return m_number;
        std::string_view t = Text();
        if (!t.empty() && t.front() == '+') t.remove_prefix(1);
        double v = 0.0;
        const auto r = std::from_chars(t.data(), t.data() + t.size(), v);
        return r.ec == std::errc{} && std::isfinite(v) ? v : 0.0;
    }
    int Integer() const {
        const double v = Number();
        return v > -2.0e9 && v < 2.0e9 ? static_cast<int>(v) : 0;
    }
    void AppendBytes(std::string& to) const {               // a chunk: bytes in a binary file, else hexadecimal digits
        if (m_binary) { to.append(m_text); return; }
        const auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
        const std::string_view t = Text();
        for (size_t i = 0; i + 1u < t.size(); i += 2u) {
            const int hi = digit(t[i]), lo = digit(t[i + 1u]);
            if (hi < 0 || lo < 0) break;
            to.push_back(static_cast<char>(hi << 4 | lo));
        }
    }

    bool Next() {
        const bool ok = !m_atEnd && (m_binary ? NextBinary() : NextText());
        if (!ok) { code = -1; m_text = {}; return false; }
        if (code == 0 && Text() == "EOF") { m_atEnd = true; code = -1; return false; }
        return true;
    }
    void SkipEntity() { while (Good() && code != 0) Next(); }

private:
    bool Line(std::string_view& out) {
        if (m_pos >= m_size) return false;
        const char* from = reinterpret_cast<const char*>(m_data) + m_pos;
        const char* eol = static_cast<const char*>(std::memchr(from, '\n', m_size - m_pos));
        size_t n = eol ? static_cast<size_t>(eol - from) : m_size - m_pos;
        m_pos += n + (eol ? 1u : 0u);
        if (n && from[n - 1u] == '\r') --n;
        out = std::string_view(from, n);
        return true;
    }
    bool NextText() {
        std::string_view c;
        do { if (!Line(c)) return false; } while (code < 0 && c.empty());
        size_t i = 0;
        while (i < c.size() && (c[i] == ' ' || c[i] == '\t')) ++i;
        int v = 0;
        size_t digits = 0;
        for (; i < c.size() && c[i] >= '0' && c[i] <= '9' && digits < 5u; ++i, ++digits) v = v * 10 + (c[i] - '0');
        while (i < c.size() && (c[i] == ' ' || c[i] == '\t')) ++i;
        if (digits == 0u || i != c.size() || !Line(m_text)) return false;
        code = v;
        return true;
    }
    template <class T> bool Take(T& v) {
        if (m_size - m_pos < sizeof(T)) return false;
        std::memcpy(&v, m_data + m_pos, sizeof(T));
        m_pos += sizeof(T);
        return true;
    }
    bool NextBinary() {
        int16_t c16 = 0;
        if (m_wide) {
            if (!Take(c16)) return false;
        } else {
            uint8_t b = 0;
            if (!Take(b)) return false;
            c16 = b;
            if (b == 0xFFu && !Take(c16)) return false;
        }
        code = c16;
        m_text = {};
        m_number = 0.0;
        switch (DxfGroupValue(code)) {
        case DxfValue::Text: {
            const void* end = m_pos < m_size ? std::memchr(m_data + m_pos, 0, m_size - m_pos) : nullptr;
            if (!end) return false;
            const size_t n = static_cast<size_t>(static_cast<const uint8_t*>(end) - (m_data + m_pos));
            m_text = std::string_view(reinterpret_cast<const char*>(m_data) + m_pos, n);
            m_pos += n + 1u;
            return true;
        }
        case DxfValue::Double: { double v = 0.0; if (!Take(v)) return false; m_number = std::isfinite(v) ? v : 0.0; return true; }
        case DxfValue::Int16: { int16_t v = 0; if (!Take(v)) return false; m_number = v; return true; }
        case DxfValue::Int32: { int32_t v = 0; if (!Take(v)) return false; m_number = v; return true; }
        case DxfValue::Int64: { int64_t v = 0; if (!Take(v)) return false; m_number = static_cast<double>(v); return true; }
        case DxfValue::Bool: { uint8_t v = 0; if (!Take(v)) return false; m_number = v; return true; }
        case DxfValue::Chunk: {
            uint8_t n = 0;
            if (!Take(n) || m_size - m_pos < n) return false;
            m_text = std::string_view(reinterpret_cast<const char*>(m_data) + m_pos, n);
            m_pos += n;
            return true;
        }
        default: return false;
        }
    }

    const uint8_t* m_data;
    size_t m_size, m_pos = 0;
    bool m_binary, m_wide = false, m_atEnd = false;
    std::string_view m_text;
    double m_number = 0.0;
};

struct Dxf3 { double x = 0.0, y = 0.0, z = 0.0; };
inline Dxf3 operator+(Dxf3 a, Dxf3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline Dxf3 operator-(Dxf3 a, Dxf3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
inline Dxf3 operator*(Dxf3 a, double k) { return { a.x * k, a.y * k, a.z * k }; }
inline Dxf3 DxfCross(Dxf3 u, Dxf3 v) { return { u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x }; }
inline Dxf3 DxfUnit(Dxf3 v, Dxf3 other) {
    const double l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    return l > 1e-12 && std::isfinite(l) ? v * (1.0 / l) : other;
}
inline bool DxfSame(Dxf3 a, Dxf3 b) { return std::fabs(a.x - b.x) < 1e-9 && std::fabs(a.y - b.y) < 1e-9 && std::fabs(a.z - b.z) < 1e-9; }

// A turn with scale and shift
struct DxfXf {
    Dxf3 ax{ 1, 0, 0 }, ay{ 0, 1, 0 }, az{ 0, 0, 1 }, at;
    Dxf3 Dir(Dxf3 p) const { return ax * p.x + ay * p.y + az * p.z; }
    Dxf3 operator()(Dxf3 p) const { return Dir(p) + at; }
    DxfXf Then(const DxfXf& inner) const { return { Dir(inner.ax), Dir(inner.ay), Dir(inner.az), (*this)(inner.at) }; }   // this after inner
};

// The "arbitrary axis" rule: the plane of an entity from its extrusion direction
inline DxfXf DxfPlane(Dxf3 n) {
    DxfXf m;
    m.az = DxfUnit(n, { 0, 0, 1 });
    const bool nearZ = std::fabs(m.az.x) < 1.0 / 64.0 && std::fabs(m.az.y) < 1.0 / 64.0;
    m.ax = DxfUnit(DxfCross(nearZ ? Dxf3{ 0, 1, 0 } : Dxf3{ 0, 0, 1 }, m.az), { 1, 0, 0 });
    m.ay = DxfCross(m.az, m.ax);
    return m;
}

struct DxfInsert { std::string block; DxfXf at; int columns = 1, rows = 1; Dxf3 columnStep, rowStep; };
struct DxfPart {                                            // a block, or the model space
    std::vector<Dxf3> verts;
    std::vector<std::array<uint32_t, 3>> tris;
    std::vector<std::array<Dxf3, 2>> wires;
    std::vector<DxfInsert> inserts;
    Dxf3 base;
};

class Dxf3DReader {
public:
    static constexpr size_t kMaxTris = 12000000u, kMaxWires = 400000u;

    bool Read(const uint8_t* data, size_t size, LoadedMesh3D& mesh) {
        DxfReader r(data, size);
        while (r.Good()) {
            if (!r.Is("SECTION")) { r.Next(); continue; }
            std::string name;
            for (r.Next(); r.Good() && r.code != 0; r.Next()) if (r.code == 2) name = r.Text();
            if (name == "TABLES") Tables(r);
            else if (name == "BLOCKS") Blocks(r);
            else if (name == "ENTITIES") Entities(r, "ENDSEC", m_parts[kModel]);
            else if (name == "ACDSDATA") SolidStore(r);
            while (r.Good() && !r.Is("ENDSEC") && !r.Is("SECTION")) r.Next();
        }
        return Build(mesh, r.Binary());
    }

private:
    static constexpr const char* kModel = "\x01model";
    using Pts = std::vector<Dxf3>;

    std::map<std::string, DxfPart> m_parts;
    std::set<std::string> m_hidden;
    std::map<std::string, std::string> m_awaited;           // handle of a solid whose data comes later -> its part

    static std::string Key(std::string_view s) {
        std::string k(s);
        for (char& c : k) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
        return k;
    }

    void Tables(DxfReader& r) {
        while (r.Good() && !r.Is("ENDSEC")) {
            const bool layer = r.Is("LAYER");
            std::string name;
            int flags = 0, color = 7;
            for (r.Next(); r.Good() && r.code != 0; r.Next()) {
                if (r.code == 2) name = Key(r.Text());
                else if (r.code == 70) flags = r.Integer();
                else if (r.code == 62) color = r.Integer();
            }
            if (layer && ((flags & 1) != 0 || color < 0)) m_hidden.insert(name);
        }
    }

    void Blocks(DxfReader& r) {
        while (r.Good() && !r.Is("ENDSEC")) {
            if (!r.Is("BLOCK")) { r.Next(); continue; }
            std::string name;
            Dxf3 base;
            for (r.Next(); r.Good() && r.code != 0; r.Next()) {
                if (r.code == 2) name = Key(r.Text());
                else if (r.code == 10) base.x = r.Number();
                else if (r.code == 20) base.y = r.Number();
                else if (r.code == 30) base.z = r.Number();
            }
            DxfPart scrap;
            const bool space = name.rfind("*MODEL_SPACE", 0) == 0 || name.rfind("*PAPER_SPACE", 0) == 0 || name.empty();
            DxfPart& part = space ? scrap : m_parts[name];
            if (!space) part = {};
            part.base = base;
            m_partName = space ? std::string() : name;
            Entities(r, "ENDBLK", part);
        }
    }

    // ---- building blocks -------------------------------------------------------------------------------------------
    static void Quad(DxfPart& part, Dxf3 a, Dxf3 b, Dxf3 c, Dxf3 d) {
        const uint32_t n = static_cast<uint32_t>(part.verts.size());
        part.verts.insert(part.verts.end(), { a, b, c, d });
        part.tris.push_back({ n, n + 1u, n + 2u });
        part.tris.push_back({ n, n + 2u, n + 3u });
    }
    static void Fan(DxfPart& part, const Pts& ring, Dxf3 shift) {
        if (ring.size() < 3u) return;
        const uint32_t n = static_cast<uint32_t>(part.verts.size());
        for (const Dxf3& p : ring) part.verts.push_back(p + shift);
        for (uint32_t i = 1; i + 1u < ring.size(); ++i) part.tris.push_back({ n, n + i, n + i + 1u });
    }
    static void Wire(DxfPart& part, const Pts& p) {
        for (size_t i = 0; i + 1u < p.size() && part.wires.size() < kMaxWires; ++i) part.wires.push_back({ p[i], p[i + 1u] });
    }
    // A line in space: a wall when it has a thickness, else a wire
    static void Raise(DxfPart& part, const Pts& p, Dxf3 up, bool lid) {
        if (std::fabs(up.x) + std::fabs(up.y) + std::fabs(up.z) < 1e-9) { Wire(part, p); return; }
        for (size_t i = 0; i + 1u < p.size(); ++i) Quad(part, p[i], p[i + 1u], p[i + 1u] + up, p[i] + up);
        if (lid) { Fan(part, p, {}); Fan(part, p, up); }
    }
    static void Arc(Pts& p, double cx, double cy, double rad, double a0, double sweep, double z) {
        const int n = std::clamp(static_cast<int>(std::ceil(std::fabs(sweep) / (3.14159265358979323846 / 18.0))), 1, 72);
        for (int i = 0; i <= n; ++i) {
            const double a = a0 + sweep * i / n;
            p.push_back({ cx + rad * std::cos(a), cy + rad * std::sin(a), z });
        }
    }

    // ---- entities --------------------------------------------------------------------------------------------------
    struct Head { std::string layer; bool paper = false, unseen = false; double thickness = 0.0; Dxf3 normal{ 0, 0, 1 }; std::string handle; };
    static bool Common(const DxfReader& r, Head& h) {
        switch (r.code) {
        case 5: h.handle = Key(r.Text()); return true;
        case 8: h.layer = Key(r.Text()); return true;
        case 39: h.thickness = r.Number(); return true;
        case 60: h.unseen = r.Integer() != 0; return true;
        case 67: h.paper = r.Integer() != 0; return true;
        case 210: h.normal.x = r.Number(); return true;
        case 220: h.normal.y = r.Number(); return true;
        case 230: h.normal.z = r.Number(); return true;
        default: return false;
        }
    }
    bool Shown(const Head& h) const { return !h.paper && !h.unseen && !m_hidden.count(h.layer); }
    // The points 10/20/30 to 1n/2n/3n
    static bool Point(const DxfReader& r, Dxf3* p, int count) {
        const int n = r.code % 10, kind = r.code / 10;
        if (kind < 1 || kind > 3 || n >= count) return false;
        (kind == 1 ? p[n].x : kind == 2 ? p[n].y : p[n].z) = r.Number();
        return true;
    }

    void Entities(DxfReader& r, std::string_view end, DxfPart& part) {
        size_t made = 0;
        while (r.Good() && !r.Is(end) && !r.Is("ENDSEC")) {
            if (r.code != 0) { r.Next(); continue; }
            const std::string ent = Key(r.Text());
            r.Next();
            if (++made % 1024u == 0u && part.tris.size() > kMaxTris) { r.SkipEntity(); continue; }
            if (ent == "3DFACE" || ent == "SOLID" || ent == "TRACE") Face(r, ent == "3DFACE", part);
            else if (ent == "POLYLINE") Polyline(r, part);
            else if (ent == "LWPOLYLINE") LightPolyline(r, part);
            else if (ent == "MESH") SubdMesh(r, part);
            else if (ent == "INSERT") Insert(r, part);
            else if (ent == "LINE" || ent == "CIRCLE" || ent == "ARC") Simple(r, ent, part);
            else if (ent == "ELLIPSE") Ellipse(r, part);
            else if (ent == "SPLINE") Spline(r, part);
            else if (ent == "3DSOLID" || ent == "BODY" || ent == "REGION" || ent == "SURFACE" || (ent.size() > 7u && ent.compare(ent.size() - 7u, 7u, "SURFACE") == 0)) Solid(r, part);
            else r.SkipEntity();
        }
    }

    void Face(DxfReader& r, bool inSpace, DxfPart& part) {
        Head h;
        Dxf3 p[4];
        bool third = false, fourth = false;
        for (; r.Good() && r.code != 0; r.Next()) {
            if (Point(r, p, 4)) { third = third || r.code == 12; fourth = fourth || r.code == 13; }
            else Common(r, h);
        }
        if (!third || !Shown(h)) return;
        if (!fourth) p[3] = p[2];
        const bool four = !DxfSame(p[2], p[3]);
        if (!inSpace) {
            const DxfXf m = DxfPlane(h.normal);
            for (Dxf3& q : p) q = m(q);
            if (four) std::swap(p[2], p[3]);                // a SOLID counts its corners like a bow tie
            Pts ring(p, p + (four ? 4 : 3));
            if (std::fabs(h.thickness) > 1e-9) {
                ring.push_back(ring.front());
                Raise(part, ring, m.az * h.thickness, false);
                ring.pop_back();
                Fan(part, ring, m.az * h.thickness);
            }
            Fan(part, ring, {});
            return;
        }
        Fan(part, Pts(p, p + (four ? 4 : 3)), {});
    }

    struct Vertex { double x = 0.0, y = 0.0, z = 0.0, bulge = 0.0, w0 = 0.0, w1 = 0.0; };

    // A flat polyline: bulges become arcs; with a width it is a band, with a thickness a wall
    static void Flat(DxfPart& part, const std::vector<Vertex>& v, bool closed, const Head& h, double level) {
        if (v.size() < 2u) return;
        const DxfXf m = DxfPlane(h.normal);
        const Dxf3 up = m.az * h.thickness;
        const size_t segs = closed ? v.size() : v.size() - 1u;
        bool wide = false;
        for (size_t i = 0; i < segs; ++i) wide = wide || v[i].w0 > 0.0 || v[i].w1 > 0.0;
        Pts line, left, right;
        for (size_t i = 0; i < segs; ++i) {
            const Vertex& a = v[i];
            const Vertex& b = v[(i + 1u) % v.size()];
            Pts seg;
            const double dx = b.x - a.x, dy = b.y - a.y, chord = std::hypot(dx, dy);
            if (std::fabs(a.bulge) > 1e-9 && chord > 1e-12) {
                const double k = (1.0 / a.bulge - a.bulge) / 4.0;
                const double cx = (a.x + b.x) / 2.0 - dy * k, cy = (a.y + b.y) / 2.0 + dx * k;
                Arc(seg, cx, cy, std::hypot(a.x - cx, a.y - cy), std::atan2(a.y - cy, a.x - cx), 4.0 * std::atan(a.bulge), level);
                seg.back() = { b.x, b.y, level };
            } else {
                seg = { { a.x, a.y, level }, { b.x, b.y, level } };
            }
            if (!wide) { line.insert(line.end(), line.empty() ? seg.begin() : seg.begin() + 1, seg.end()); continue; }
            for (size_t k = 0; k + 1u < seg.size(); ++k) {
                const double t0 = static_cast<double>(k) / static_cast<double>(seg.size() - 1u), t1 = static_cast<double>(k + 1u) / static_cast<double>(seg.size() - 1u);
                const Dxf3 d = DxfUnit(seg[k + 1u] - seg[k], { 1, 0, 0 }), side{ -d.y, d.x, 0.0 };
                const double w0 = (a.w0 + (a.w1 - a.w0) * t0) / 2.0, w1 = (a.w0 + (a.w1 - a.w0) * t1) / 2.0;
                Pts ring{ m(seg[k] + side * w0), m(seg[k + 1u] + side * w1), m(seg[k + 1u] - side * w1), m(seg[k] - side * w0) };
                if (std::fabs(h.thickness) > 1e-9) {
                    Fan(part, ring, up);
                    ring.push_back(ring.front());
                    Raise(part, ring, up, false);
                    ring.pop_back();
                }
                Fan(part, ring, {});
            }
        }
        if (wide) return;
        for (Dxf3& p : line) p = m(p);
        Raise(part, line, up, false);
    }

    void LightPolyline(DxfReader& r, DxfPart& part) {
        Head h;
        std::vector<Vertex> v;
        int flags = 0;
        double level = 0.0, width = 0.0;
        for (; r.Good() && r.code != 0; r.Next()) {
            switch (r.code) {
            case 10: v.push_back({}); v.back().x = r.Number(); break;
            case 20: if (!v.empty()) v.back().y = r.Number(); break;
            case 40: if (!v.empty()) v.back().w0 = r.Number(); break;
            case 41: if (!v.empty()) v.back().w1 = r.Number(); break;
            case 42: if (!v.empty()) v.back().bulge = r.Number(); break;
            case 43: width = r.Number(); break;
            case 38: level = r.Number(); break;
            case 70: flags = r.Integer(); break;
            default: Common(r, h);
            }
        }
        if (!Shown(h)) return;
        if (width > 0.0) for (Vertex& p : v) if (p.w0 == 0.0 && p.w1 == 0.0) p.w0 = p.w1 = width;
        Flat(part, v, (flags & 1) != 0, h, level);
    }

    void Polyline(DxfReader& r, DxfPart& part) {
        Head h;
        Dxf3 at[1];
        int flags = 0, count[4] = {}, smooth = 0;
        double w0 = 0.0, w1 = 0.0;
        for (; r.Good() && r.code != 0; r.Next()) {
            if (Point(r, at, 1)) continue;
            if (r.code == 70) flags = r.Integer();
            else if (r.code >= 71 && r.code <= 74) count[r.code - 71] = r.Integer();
            else if (r.code == 75) smooth = r.Integer();
            else if (r.code == 40) w0 = r.Number();
            else if (r.code == 41) w1 = r.Number();
            else Common(r, h);
        }
        std::vector<Vertex> v, frame;
        std::vector<std::array<int, 4>> faces;
        while (r.Is("VERTEX")) {
            Head hv;
            Vertex p;
            p.w0 = w0; p.w1 = w1;
            int kind = 0, f[4] = {};
            for (r.Next(); r.Good() && r.code != 0; r.Next()) {
                switch (r.code) {
                case 10: p.x = r.Number(); break;
                case 20: p.y = r.Number(); break;
                case 30: p.z = r.Number(); break;
                case 40: p.w0 = r.Number(); break;
                case 41: p.w1 = r.Number(); break;
                case 42: p.bulge = r.Number(); break;
                case 70: kind = r.Integer(); break;
                case 71: case 72: case 73: case 74: f[r.code - 71] = r.Integer(); break;
                default: break;
                }
            }
            if ((flags & 64) != 0 && (kind & 128) != 0 && (kind & 64) == 0) { if (f[0] || f[1] || f[2]) faces.push_back({ std::abs(f[0]), std::abs(f[1]), std::abs(f[2]), std::abs(f[3]) }); }
            else if ((kind & 16) != 0) frame.push_back(p);   // the control points of a smoothed line or mesh
            else v.push_back(p);
        }
        if (r.Is("SEQEND")) { r.Next(); r.SkipEntity(); }
        if (!Shown(h)) return;
        const uint32_t base = static_cast<uint32_t>(part.verts.size());
        if ((flags & 64) != 0) {
            for (const Vertex& p : v) part.verts.push_back({ p.x, p.y, p.z });
            const auto ok = [&](int i) { return i >= 1 && static_cast<size_t>(i) <= v.size(); };
            for (const auto& f : faces) {
                if (!ok(f[0]) || !ok(f[1]) || !ok(f[2])) continue;
                const uint32_t a = base + static_cast<uint32_t>(f[0]) - 1u, b = base + static_cast<uint32_t>(f[1]) - 1u, c = base + static_cast<uint32_t>(f[2]) - 1u;
                part.tris.push_back({ a, b, c });
                if (ok(f[3]) && f[3] != f[2]) part.tris.push_back({ a, c, base + static_cast<uint32_t>(f[3]) - 1u });
            }
            return;
        }
        if ((flags & 16) != 0) {
            int m = count[0], n = count[1];
            if ((flags & 4) != 0 && smooth != 0 && count[2] > 1 && count[3] > 1) { m = count[2]; n = count[3]; }
            if (v.empty()) { v = std::move(frame); m = count[0]; n = count[1]; }
            if (m < 2 || n < 2 || m > 32767 || n > 32767 || v.size() < static_cast<size_t>(m) * static_cast<size_t>(n)) return;
            for (const Vertex& p : v) part.verts.push_back({ p.x, p.y, p.z });
            const int mm = (flags & 1) != 0 ? m : m - 1, nn = (flags & 32) != 0 ? n : n - 1;
            for (int i = 0; i < mm; ++i) {
                for (int k = 0; k < nn; ++k) {
                    const auto at2 = [&](int a, int b) { return base + static_cast<uint32_t>((a % m) * n + b % n); };
                    part.tris.push_back({ at2(i, k), at2(i + 1, k), at2(i + 1, k + 1) });
                    part.tris.push_back({ at2(i, k), at2(i + 1, k + 1), at2(i, k + 1) });
                }
            }
            return;
        }
        if (v.empty()) v = std::move(frame);
        if ((flags & 8) != 0) {
            Pts line;
            for (const Vertex& p : v) line.push_back({ p.x, p.y, p.z });
            if ((flags & 1) != 0 && !line.empty()) line.push_back(line.front());
            Wire(part, line);
            return;
        }
        Flat(part, v, (flags & 1) != 0, h, at[0].z);
    }

    void Simple(DxfReader& r, const std::string& ent, DxfPart& part) {
        Head h;
        Dxf3 p[2];
        double rad = 0.0, a0 = 0.0, a1 = 360.0;
        for (; r.Good() && r.code != 0; r.Next()) {
            if (Point(r, p, 2)) continue;
            if (r.code == 40) rad = r.Number();
            else if (r.code == 50) a0 = r.Number();
            else if (r.code == 51) a1 = r.Number();
            else Common(r, h);
        }
        if (!Shown(h)) return;
        const DxfXf m = DxfPlane(h.normal);
        const Dxf3 up = m.az * h.thickness;
        if (ent == "LINE") { Raise(part, { p[0], p[1] }, up, false); return; }
        if (!(rad > 0.0)) return;
        const bool circle = ent == "CIRCLE";
        double sweep = circle ? 360.0 : std::fmod(a1 - a0, 360.0);
        if (sweep <= 0.0) sweep += 360.0;
        Pts line;
        Arc(line, p[0].x, p[0].y, rad, circle ? 0.0 : a0 * 3.14159265358979323846 / 180.0, sweep * 3.14159265358979323846 / 180.0, p[0].z);
        for (Dxf3& q : line) q = m(q);
        Raise(part, line, up, circle);
    }

    void Ellipse(DxfReader& r, DxfPart& part) {
        Head h;
        Dxf3 p[2];
        double ratio = 1.0, a0 = 0.0, a1 = 6.283185307179586;
        for (; r.Good() && r.code != 0; r.Next()) {
            if (Point(r, p, 2)) continue;
            if (r.code == 40) ratio = r.Number();
            else if (r.code == 41) a0 = r.Number();
            else if (r.code == 42) a1 = r.Number();
            else Common(r, h);
        }
        if (!Shown(h)) return;
        const Dxf3 minor = DxfCross(DxfUnit(h.normal, { 0, 0, 1 }), p[1]) * ratio;
        if (a1 <= a0) a1 += 6.283185307179586;
        Pts line;
        for (int i = 0; i <= 48; ++i) {
            const double a = a0 + (a1 - a0) * i / 48.0;
            line.push_back(p[0] + p[1] * std::cos(a) + minor * std::sin(a));
        }
        Wire(part, line);
    }

    void Spline(DxfReader& r, DxfPart& part) {
        Head h;
        std::vector<double> knots, weights;
        Pts ctrl, fit;
        int degree = 3;
        for (; r.Good() && r.code != 0; r.Next()) {
            switch (r.code) {
            case 40: knots.push_back(r.Number()); break;
            case 41: weights.push_back(r.Number()); break;
            case 71: degree = r.Integer(); break;
            case 10: ctrl.push_back({ r.Number(), 0.0, 0.0 }); break;
            case 20: if (!ctrl.empty()) ctrl.back().y = r.Number(); break;
            case 30: if (!ctrl.empty()) ctrl.back().z = r.Number(); break;
            case 11: fit.push_back({ r.Number(), 0.0, 0.0 }); break;
            case 21: if (!fit.empty()) fit.back().y = r.Number(); break;
            case 31: if (!fit.empty()) fit.back().z = r.Number(); break;
            default: Common(r, h);
            }
        }
        if (!Shown(h)) return;
        if (degree < 1 || degree > 24 || ctrl.size() < static_cast<size_t>(degree) + 1u || ctrl.size() > 100000u ||
            knots.size() != ctrl.size() + static_cast<size_t>(degree) + 1u || !std::is_sorted(knots.begin(), knots.end())) {
            Wire(part, fit.empty() ? ctrl : fit);
            return;
        }
        if (weights.size() != ctrl.size()) weights.assign(ctrl.size(), 1.0);
        const double t0 = knots[static_cast<size_t>(degree)], t1 = knots[ctrl.size()];
        const size_t steps = std::min<size_t>(2000u, std::max<size_t>(24u, (ctrl.size() - static_cast<size_t>(degree)) * 8u));
        std::vector<Dxf3> d(static_cast<size_t>(degree) + 1u);
        std::vector<double> w(d.size());
        Pts line;
        size_t span = static_cast<size_t>(degree);
        for (size_t s = 0; s <= steps; ++s) {
            const double t = t0 + (t1 - t0) * static_cast<double>(s) / static_cast<double>(steps);
            while (span + 1u < ctrl.size() && t >= knots[span + 1u]) ++span;
            for (size_t i = 0; i < d.size(); ++i) { w[i] = weights[span - static_cast<size_t>(degree) + i]; d[i] = ctrl[span - static_cast<size_t>(degree) + i] * w[i]; }
            for (size_t k = 1; k < d.size(); ++k) {         // de Boor
                for (size_t i = d.size() - 1u; i >= k; --i) {
                    const double lo = knots[span - static_cast<size_t>(degree) + i], hi = knots[span + 1u + i - k];
                    const double f = hi > lo ? (t - lo) / (hi - lo) : 0.0;
                    d[i] = d[i - 1u] * (1.0 - f) + d[i] * f;
                    w[i] = w[i - 1u] * (1.0 - f) + w[i] * f;
                }
            }
            if (std::fabs(w.back()) > 1e-12) line.push_back(d.back() * (1.0 / w.back()));
        }
        Wire(part, line);
    }

    void SubdMesh(DxfReader& r, DxfPart& part) {
        Head h;
        Pts v;
        std::vector<int> faces;
        long long vertsLeft = -1, facesLeft = -1;
        bool inside = false;
        for (; r.Good() && r.code != 0; r.Next()) {
            if (r.code == 100) { inside = r.Text() == "AcDbSubDMesh"; continue; }
            if (!inside) { Common(r, h); continue; }
            if (r.code == 92 && vertsLeft < 0) vertsLeft = r.Integer();
            else if (r.code == 93 && facesLeft < 0) facesLeft = r.Integer();
            else if (r.code == 10 && vertsLeft > 0) { v.push_back({ r.Number(), 0.0, 0.0 }); --vertsLeft; }
            else if (r.code == 20 && !v.empty()) v.back().y = r.Number();
            else if (r.code == 30 && !v.empty()) v.back().z = r.Number();
            else if (r.code == 90 && facesLeft > 0) { faces.push_back(r.Integer()); --facesLeft; }
        }
        if (v.size() < 3u || faces.empty() || !Shown(h)) return;
        const uint32_t base = static_cast<uint32_t>(part.verts.size());
        part.verts.insert(part.verts.end(), v.begin(), v.end());
        for (size_t at = 0; at < faces.size();) {
            const int n = faces[at++];
            if (n < 3 || static_cast<size_t>(n) > faces.size() - at) break;
            for (int i = 1; i + 1 < n; ++i) {
                const int a = faces[at], b = faces[at + static_cast<size_t>(i)], c = faces[at + static_cast<size_t>(i) + 1u];
                const auto ok = [&](int k) { return k >= 0 && static_cast<size_t>(k) < v.size(); };
                if (ok(a) && ok(b) && ok(c)) part.tris.push_back({ base + static_cast<uint32_t>(a), base + static_cast<uint32_t>(b), base + static_cast<uint32_t>(c) });
            }
            at += static_cast<size_t>(n);
        }
    }

    void Insert(DxfReader& r, DxfPart& part) {
        Head h;
        Dxf3 at[1], scale{ 1, 1, 1 };
        double turn = 0.0, columnGap = 0.0, rowGap = 0.0;
        DxfInsert ins;
        for (; r.Good() && r.code != 0; r.Next()) {
            if (Point(r, at, 1)) continue;
            switch (r.code) {
            case 2: ins.block = Key(r.Text()); break;
            case 41: scale.x = r.Number(); break;
            case 42: scale.y = r.Number(); break;
            case 43: scale.z = r.Number(); break;
            case 44: columnGap = r.Number(); break;
            case 45: rowGap = r.Number(); break;
            case 50: turn = r.Number() * 3.14159265358979323846 / 180.0; break;
            case 70: ins.columns = std::clamp(r.Integer(), 1, 32767); break;
            case 71: ins.rows = std::clamp(r.Integer(), 1, 32767); break;
            default: Common(r, h);
            }
        }
        if (ins.block.empty() || !Shown(h)) return;
        const DxfXf m = DxfPlane(h.normal);
        const Dxf3 ax{ std::cos(turn), std::sin(turn), 0.0 }, ay{ -std::sin(turn), std::cos(turn), 0.0 };
        ins.at = { m.Dir(ax) * scale.x, m.Dir(ay) * scale.y, m.az * scale.z, m(at[0]) };
        ins.columnStep = m.Dir(ax) * columnGap;
        ins.rowStep = m.Dir(ay) * rowGap;
        part.inserts.push_back(std::move(ins));
    }

    // ---- solids ----------------------------------------------------------------------------------------------------
    static bool AddSolid(DxfPart& part, std::string_view bytes, const wchar_t* ext) {
        LoadedMesh3D sub;
        if (!ParseSpatialAcisSat(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), ext, sub) || sub.tris.empty()) return false;
        const uint32_t base = static_cast<uint32_t>(part.verts.size());
        for (const Vec3f& v : sub.vertices) part.verts.push_back({ v.x, -v.z, v.y });     // back from the viewer's axes
        for (const auto& t : sub.tris) part.tris.push_back({ base + t.i0, base + t.i1, base + t.i2 });
        return true;
    }

    void Solid(DxfReader& r, DxfPart& part) {
        Head h;
        std::string sat;
        bool any = false;
        for (; r.Good() && r.code != 0; r.Next()) {
            if (r.code != 1 && r.code != 3) { Common(r, h); continue; }
            // 1 begins a line of the SAT text, 3 goes on with it; printable characters are mirrored, "^ " stands for A
            if (r.code == 1 && any) sat.push_back('\n');
            any = true;
            const std::string_view t = r.Raw();
            for (size_t i = 0; i < t.size(); ++i) {
                const unsigned char c = static_cast<unsigned char>(t[i]);
                if (c <= 32u || c > 126u) { sat.push_back(static_cast<char>(c)); continue; }
                sat.push_back(static_cast<char>(159 - c));
                if (c == '^' && i + 1u < t.size() && t[i + 1u] == ' ') ++i;
            }
        }
        if (!Shown(h)) return;
        if (sat.size() < 32u) {
            if (!h.handle.empty()) m_awaited[h.handle] = &part == &m_parts[kModel] ? std::string(kModel) : m_partName;
            return;
        }
        if (sat.find("End-of-A") == std::string::npos) sat += "\nEnd-of-ACIS-data\n";
        AddSolid(part, sat, L".sat");
    }

    void SolidStore(DxfReader& r) {
        while (r.Good() && !r.Is("ENDSEC")) {
            const bool record = r.Is("ACDSRECORD");
            std::string owner, bytes;
            for (r.Next(); r.Good() && r.code != 0; r.Next()) {
                if (!record) continue;
                if (r.code == 320) owner = Key(r.Text());
                else if (r.code == 310) r.AppendBytes(bytes);
            }
            if (bytes.size() < 32u) continue;
            size_t at = bytes.find("ASM BinaryFile");
            if (at == std::string::npos) at = bytes.find("ACIS BinaryFile");
            if (at == std::string::npos) continue;
            const auto who = m_awaited.find(owner);
            // the data of a solid on a hidden layer stays out; data that names no solid is shown
            if (who == m_awaited.end() && !m_awaited.empty() && !owner.empty()) continue;
            AddSolid(m_parts[who == m_awaited.end() ? std::string(kModel) : who->second], std::string_view(bytes).substr(at), L".sab");
        }
    }

    // ---- the whole -------------------------------------------------------------------------------------------------
    struct Out {
        Pts verts;
        std::vector<std::array<uint32_t, 3>> tris;
        std::vector<std::array<Dxf3, 2>> wires;
        size_t visits = 0;
        std::vector<const DxfPart*> open;                   // the blocks being placed: a damaged one can hold itself
    };

    void Place(const std::string& name, const DxfXf& m, int depth, Out& out) const {
        const auto it = m_parts.find(name);
        if (it == m_parts.end() || depth > 24 || ++out.visits > 2000000u) return;
        const DxfPart& part = it->second;
        if (out.tris.size() + part.tris.size() > kMaxTris || std::find(out.open.begin(), out.open.end(), &part) != out.open.end()) return;
        out.open.push_back(&part);
        const uint32_t base = static_cast<uint32_t>(out.verts.size());
        for (const Dxf3& v : part.verts) out.verts.push_back(m(v));
        for (const auto& t : part.tris) out.tris.push_back({ base + t[0], base + t[1], base + t[2] });
        for (const auto& w : part.wires) {
            if (out.wires.size() >= kMaxWires) break;
            out.wires.push_back({ m(w[0]), m(w[1]) });
        }
        for (const DxfInsert& i : part.inserts) {
            const auto child = m_parts.find(i.block);
            if (child == m_parts.end()) continue;
            for (int row = 0; row < i.rows && out.visits <= 2000000u; ++row) {
                for (int col = 0; col < i.columns && out.visits <= 2000000u; ++col) {
                    DxfXf at = i.at;
                    at.at = at.at + i.columnStep * col + i.rowStep * row - at.Dir(child->second.base);
                    Place(i.block, m.Then(at), depth + 1, out);
                }
            }
        }
        out.open.pop_back();
    }

    struct Box {
        Dxf3 lo{ 1e300, 1e300, 1e300 }, hi{ -1e300, -1e300, -1e300 };
        void Add(Dxf3 p) {
            lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) };
            hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) };
        }
        double Size() const { return hi.x < lo.x ? 0.0 : std::sqrt((hi.x - lo.x) * (hi.x - lo.x) + (hi.y - lo.y) * (hi.y - lo.y) + (hi.z - lo.z) * (hi.z - lo.z)); }
        double Far() const { return hi.x < lo.x ? 0.0 : std::max({ std::fabs(lo.x), std::fabs(lo.y), std::fabs(lo.z), std::fabs(hi.x), std::fabs(hi.y), std::fabs(hi.z) }); }
    };
    static bool Fine(Dxf3 p) { return std::isfinite(p.x + p.y + p.z) && std::fabs(p.x) + std::fabs(p.y) + std::fabs(p.z) < 1e12; }

    bool Build(LoadedMesh3D& mesh, bool binary) const {
        Out out;
        Place(kModel, {}, 0, out);
        Box faces, all;
        for (const auto& t : out.tris) for (const uint32_t i : t) if (Fine(out.verts[i])) faces.Add(out.verts[i]);
        all = faces;
        for (const auto& w : out.wires) for (const Dxf3 p : w) if (Fine(p)) all.Add(p);
        // Lines around a body, such as its dimensions or a frame, would only make it small
        const bool wires = !out.wires.empty() && (out.tris.empty() || all.Size() < 1.6 * faces.Size());
        const Box& box = wires ? all : faces;
        if (!(box.Size() > 0.0)) return false;
        Dxf3 move;                                          // map coordinates are too large for the viewer's numbers
        if (box.Far() > 1000.0 * box.Size()) move = { std::floor(box.lo.x), std::floor(box.lo.y), std::floor(box.lo.z) };

        mesh.vertices.clear();
        mesh.tris.clear();
        mesh.vertices.reserve(out.verts.size());
        const auto put = [&](Dxf3 p) { p = p - move; return CadZUpToYUp(p.x, p.y, p.z); };
        for (const Dxf3& v : out.verts) mesh.vertices.push_back(Fine(v) ? put(v) : put(box.lo));
        mesh.tris.reserve(out.tris.size());
        for (const auto& t : out.tris) if (Fine(out.verts[t[0]]) && Fine(out.verts[t[1]]) && Fine(out.verts[t[2]])) mesh.tris.push_back({ t[0], t[1], t[2], {} });
        if (wires) {
            const float rad = static_cast<float>(box.Size() * (out.tris.empty() ? 0.0011 : 0.0007));
            for (const auto& w : out.wires) if (Fine(w[0]) && Fine(w[1])) DetailDccScene::AddLineStrut(mesh, put(w[0]), put(w[1]), rad);
        }
        mesh.formatName = binary ? L"AutoCAD Binary 3D Drawing Exchange (.dxf)" : L"AutoCAD 3D Drawing Exchange (.dxf)";
        return !mesh.vertices.empty() && !mesh.tris.empty();
    }

    std::string m_partName;
};

} // namespace DwgDxfDetail

// Whether a drawing is better shown in 3D than as a flat sheet. Works on the beginning of a large file too.
inline bool IsLikely3DDxfBuffer(const uint8_t* data, size_t size) {
    using namespace DwgDxfDetail;
    if (!data || size < 16) return false;
    DxfReader r(data, size);
    std::string section;
    size_t faces = 0, solids = 0, raised = 0, drawn = 0, lines = 0, slanted = 0, texts = 0;
    double lo = 1e300, hi = -1e300, wide = 0.0;
    const auto shape = [&](double x, double y, double z) { lo = std::min(lo, z); hi = std::max(hi, z); wide = std::max({ wide, std::fabs(x), std::fabs(y) }); };
    bool meshVertices = false;
    while (r.Good()) {
        if (r.code != 0) { r.Next(); continue; }
        const std::string ent(r.Text());
        r.Next();
        if (ent == "SECTION") {
            if (r.code == 2) section = r.Text();
            continue;
        }
        if (section != "ENTITIES" && section != "BLOCKS") { r.SkipEntity(); continue; }
        const bool line = ent == "LINE", face = ent == "3DFACE", mesh = ent == "MESH", vertex = ent == "VERTEX";
        double z[4] = {}, x = 0.0, y = 0.0, thickness = 0.0;
        int flags = 0;
        for (; r.Good() && r.code != 0; r.Next()) {
            if (r.code >= 30 && r.code <= 33) {
                z[r.code - 30] = r.Number();
                if (face || (mesh && r.code == 30) || (vertex && meshVertices)) shape(x, y, r.Number());
            } else if (r.code == 10) x = r.Number();
            else if (r.code == 20) y = r.Number();
            else if (r.code == 39) thickness = r.Number();
            else if (r.code == 70) flags = r.Integer();
        }
        if (ent == "POLYLINE") { meshVertices = (flags & (16 | 64)) != 0; faces += meshVertices ? 4u : 0u; }
        else if (face) ++faces;
        else if (mesh) faces += 4u;
        else if (ent == "3DSOLID" || ent == "BODY" || (ent.size() > 7u && ent.compare(ent.size() - 7u, 7u, "SURFACE") == 0)) ++solids;
        if (line) { ++lines; slanted += std::fabs(z[1] - z[0]) > 1e-6; }
        if (ent == "TEXT" || ent == "MTEXT" || ent == "DIMENSION" || ent == "HATCH") ++texts;
        if (line || ent == "LWPOLYLINE" || ent == "ARC" || ent == "CIRCLE" || ent == "POLYLINE" || ent == "SOLID" || ent == "SPLINE" || ent == "ELLIPSE") {
            ++drawn;
            raised += std::fabs(thickness) > 1e-6;
        }
    }
    const bool deep = hi - lo > 1e-6 * std::max(1.0, wide);
    return solids > 0u || (faces > 0u && deep && faces * 50u >= drawn) || (raised > 0u && raised * 2u >= drawn) ||
           (slanted >= 3u && slanted * 5u >= lines && texts == 0u);
}

inline bool ParseAutoCadDxf3DMesh(const uint8_t* data, size_t size, LoadedMesh3D& mesh) {
    if (!data || size < 16) return false;
    return DwgDxfDetail::Dxf3DReader().Read(data, size, mesh);
}

} // namespace Formats
