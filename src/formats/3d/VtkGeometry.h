#pragma once
// VtkGeometry.h - what the legacy (.vtk) and the XML readers of the Visualization Toolkit share: arrays of any number
// type, the visible faces of every kind of cell, and surfaces and heights from values on a regular grid.
#include "../common/FemSolidSurfaceCommon.h"
#include "../common/MarchingCubes.h"
#include "../common/MeshBuild3D.h"
#include "VtkNumbers.h"

namespace Formats {
namespace DetailVtk {

using VtkFaceMap = FemSolidSurface::FaceMap;

inline void RecordFace3DVtk(VtkFaceMap& map, const uint32_t* verts, uint8_t n, bool isVolumetric) {
    FemSolidSurface::RecordFace(map, verts, n, isVolumetric);
}

// The numbers of one array, still in the form of the file
struct VtkValues {
    VtkScalarKind kind = VtkScalarKind::Invalid;
    bool big = false;
    size_t comps = 1;
    std::vector<uint8_t> raw;                   // binary, or
    const uint8_t* at = nullptr;                // binary in the file itself
    size_t bytes = 0;
    std::vector<double> text;
    std::string name;

    size_t Count() const {
        const size_t b = VtkScalarByteSize(kind);
        return !text.empty() || b == 0 ? text.size() : (at ? bytes : raw.size()) / b;
    }
    size_t Tuples() const { return Count() / std::max<size_t>(1, comps); }
    double At(size_t i) const {
        if (!text.empty()) return text[i];
        const size_t b = VtkScalarByteSize(kind);
        const uint8_t* const p = (at ? at : raw.data()) + i * b;
        if (big) return RdBinDoubleVtk(p, kind);
        if (kind == VtkScalarKind::F32) { float f; std::memcpy(&f, p, 4); return f; }
        uint8_t turned[8];
        for (size_t k = 0; k < b; ++k) turned[k] = p[b - 1 - k];
        return RdBinDoubleVtk(turned, kind);
    }
    int64_t Int(size_t i) const {
        if (!text.empty()) return static_cast<int64_t>(text[i]);
        const size_t b = VtkScalarByteSize(kind);
        const uint8_t* const p = (at ? at : raw.data()) + i * b;
        if (big) return RdBinIntVtk(p, kind);
        uint8_t turned[8];
        for (size_t k = 0; k < b; ++k) turned[k] = p[b - 1 - k];
        return RdBinIntVtk(turned, kind);
    }
    // One number for each point: the value itself, or the length of a vector
    double Scalar(size_t tuple) const {
        if (comps <= 1) return At(tuple);
        double s = 0.0;
        for (size_t k = 0; k < comps; ++k) { const double v = At(tuple * comps + k); s += v * v; }
        return std::sqrt(s);
    }
    bool Whole() const { return kind != VtkScalarKind::F32 && kind != VtkScalarKind::F64; }
};

// Arrays which describe the grid instead of a quantity
inline bool IsVtkHelperArray(std::string_view name) {
    const std::string n = ToLowerVtk(name);
    return n.rfind("vtkghost", 0) == 0 || n.rfind("vtkvalid", 0) == 0 || n.rfind("vtkoriginal", 0) == 0 || n.rfind("globalpoint", 0) == 0 || n.rfind("globalcell", 0) == 0;
}

inline bool IsFinite(const Vec3f& p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }

// ---------------------------------------------------------------------------------------------------------- cells

constexpr uint32_t kNoVtkPoint = 0xFFFFFFFFu;

// Takes cells of every type and leaves what can be seen of them: the outer faces of solids, all shells, lines which are
// no edges of a face, single points. Faces of curved cells are split at their middle points.
class VtkCellMesher {
public:
    explicit VtkCellMesher(const std::vector<Vec3f>& points) : m_points(points) {}

    void Add(int64_t type, const uint32_t* v, size_t n) {
        if (n == 0) return;
        for (size_t k = 0; k < n; ++k) if (v[k] >= m_points.size() || !IsFinite(m_points[v[k]])) return;
        // Order two cells of any shape have the points of the plain curved cells
        if (type == 69 || type == 76) type = n == 6 || n == 7 ? 22 : 5;
        if (type == 70 || type == 77) type = n == 9 ? 23 : 9;
        if (type == 71 || type == 78) type = n == 10 || n == 15 ? 24 : 10;
        if (type == 72 || type == 79) type = n == 27 || n == 20 ? 25 : 12;
        if (type == 73 || type == 80) type = n == 18 || n == 21 || n == 15 ? 26 : 13;
        if (type == 74 || type == 81) type = n == 13 || n == 14 ? 27 : 14;
        const auto mid = [&](size_t k) { return k < n ? v[k] : kNoVtkPoint; };
        const auto face = [&](std::initializer_list<uint8_t> corners, std::initializer_list<uint8_t> mids, bool solid) {
            uint32_t c[4] = {}, m[4] = { kNoVtkPoint, kNoVtkPoint, kNoVtkPoint, kNoVtkPoint };
            size_t k = 0;
            for (const uint8_t i : corners) c[k++] = v[i];
            k = 0;
            for (const uint8_t i : mids) m[k++] = i == 255 ? kNoVtkPoint : mid(i);
            Face(c, m, corners.size(), solid);
        };
        switch (type) {
        case 1: case 2: m_dots.insert(m_dots.end(), v, v + n); return;
        case 3: case 4: for (size_t k = 0; k + 1 < n; ++k) m_lines.emplace_back(v[k], v[k + 1]); return;
        case 21: case 35: case 68: case 75:                     // both ends first, then the points between them
            for (size_t k = 2; k < n; ++k) m_lines.emplace_back(v[k == 2 ? 0 : k - 1], v[k]);
            if (n >= 2) m_lines.emplace_back(v[n > 2 ? n - 1 : 0], v[1]);
            return;
        case 5: if (n >= 3) face({ 0, 1, 2 }, {}, false); return;
        case 22: case 34: if (n >= 3) face({ 0, 1, 2 }, { 3, 4, 5 }, false); return;
        case 6:
            for (size_t k = 0; k + 2 < n; ++k) { const uint32_t t[3] = { v[k + (k & 1)], v[k + 1 - (k & 1)], v[k + 2] }; Polygon(t, 3, false); }
            return;
        case 7: Polygon(v, n, false); return;
        case 36: {                                              // corners first, then the middle of each side
            std::vector<uint32_t> ring;
            for (size_t k = 0; k < n / 2; ++k) { ring.push_back(v[k]); ring.push_back(v[n / 2 + k]); }
            Polygon(ring.data(), ring.size(), false);
            return;
        }
        case 8: if (n >= 4) face({ 0, 1, 3, 2 }, {}, false); return;
        case 9: if (n >= 4) face({ 0, 1, 2, 3 }, {}, false); return;
        case 23: case 28: if (n >= 4) face({ 0, 1, 2, 3 }, { 4, 5, 6, 7 }, false); return;
        case 30: if (n >= 4) face({ 0, 1, 2, 3 }, { 4, 255, 5, 255 }, false); return;
        case 10: case 24:
            if (n < 4) return;
            face({ 0, 2, 1 }, { 6, 5, 4 }, true);
            face({ 0, 1, 3 }, { 4, 8, 7 }, true);
            face({ 1, 2, 3 }, { 5, 9, 8 }, true);
            face({ 2, 0, 3 }, { 6, 7, 9 }, true);
            return;
        case 11: {
            if (n < 8) return;
            const uint32_t h[8] = { v[0], v[1], v[3], v[2], v[4], v[5], v[7], v[6] };
            Add(12, h, 8);
            return;
        }
        case 12: case 25: case 29: case 33: {
            if (n < 8) return;
            // Older files have the last two upright edges of such cells the other way round
            const bool turned = n == 27 && Between(v[18], v[3], v[7]) && Between(v[19], v[2], v[6]) && !Between(v[18], v[2], v[6]);
            const uint8_t e = turned ? 19 : 18, g = turned ? 18 : 19;
            face({ 0, 3, 2, 1 }, { 11, 10, 9, 8 }, true);
            face({ 4, 5, 6, 7 }, { 12, 13, 14, 15 }, true);
            face({ 0, 1, 5, 4 }, { 8, 17, 12, 16 }, true);
            face({ 1, 2, 6, 5 }, { 9, e, 13, 17 }, true);
            face({ 2, 3, 7, 6 }, { 10, g, 14, e }, true);
            face({ 3, 0, 4, 7 }, { 11, 16, 15, g }, true);
            return;
        }
        case 13: case 26: case 31: case 32:
            if (n < 6) return;
            face({ 0, 1, 2 }, { 6, 7, 8 }, true);
            face({ 3, 5, 4 }, { 11, 10, 9 }, true);
            if (n == 12) {                                      // straight upright edges
                face({ 0, 3, 4, 1 }, { 255, 9, 255, 6 }, true);
                face({ 1, 4, 5, 2 }, { 255, 10, 255, 7 }, true);
                face({ 2, 5, 3, 0 }, { 255, 11, 255, 8 }, true);
            } else {
                face({ 0, 3, 4, 1 }, { 12, 9, 13, 6 }, true);
                face({ 1, 4, 5, 2 }, { 13, 10, 14, 7 }, true);
                face({ 2, 5, 3, 0 }, { 14, 11, 12, 8 }, true);
            }
            return;
        case 14: case 27: case 37:
            if (n < 5) return;
            face({ 0, 3, 2, 1 }, { 8, 7, 6, 5 }, true);
            face({ 0, 1, 4 }, { 5, 10, 9 }, true);
            face({ 1, 2, 4 }, { 6, 11, 10 }, true);
            face({ 2, 3, 4 }, { 7, 12, 11 }, true);
            face({ 3, 0, 4 }, { 8, 9, 12 }, true);
            return;
        case 15: case 16: {                                     // prisms with five and six sides
            const uint32_t s = type == 15 ? 5 : 6;
            if (n < 2 * s) return;
            uint32_t low[6], high[6];
            for (uint32_t k = 0; k < s; ++k) { low[k] = v[(s - k) % s]; high[k] = v[s + k]; }
            Polygon(low, s, true);
            Polygon(high, s, true);
            for (uint32_t k = 0; k < s; ++k) { const uint32_t q[4] = { v[k], v[(k + 1) % s], v[s + (k + 1) % s], v[s + k] }; Polygon(q, 4, true); }
            return;
        }
        default: ++unknown; return;
        }
    }

    // A solid of any shape: the number of its faces, then for each face the number of its points and the points
    void AddPolyhedron(const uint32_t* s, size_t n) {
        std::vector<std::vector<uint32_t>> faces;
        size_t at = 1;
        for (uint32_t f = 0; n > 0 && f < s[0] && at < n; ++f) {
            const size_t k = s[at++];
            if (k > n - at) return;
            faces.emplace_back(s + at, s + at + k);
            at += k;
        }
        AddPolyhedron(faces);
    }
    void AddPolyhedron(std::vector<std::vector<uint32_t>>& faces) {
        double c[3] = {}, count = 0.0;
        for (const auto& f : faces)
            for (const uint32_t i : f) {
                if (i >= m_points.size() || !IsFinite(m_points[i])) return;
                c[0] += m_points[i].x; c[1] += m_points[i].y; c[2] += m_points[i].z; count += 1.0;
            }
        if (count == 0.0) return;
        for (auto& f : faces) {
            if (f.size() < 3) continue;
            double normal[3];
            Newell(f.data(), f.size(), normal);
            const Vec3f& p = m_points[f[0]];
            if (normal[0] * (p.x - c[0] / count) + normal[1] * (p.y - c[1] / count) + normal[2] * (p.z - c[2] / count) < 0.0) std::reverse(f.begin(), f.end());
            Polygon(f.data(), f.size(), true);
        }
    }

    size_t unknown = 0;                                         // cells of a type which is not known

    void Emit(LoadedMesh3D& mesh) {
        const size_t firstTri = mesh.tris.size(), firstVertex = mesh.vertices.size();
        if (!m_faces.empty()) {                                 // a shell on the outside of a solid is one face, not two
            for (const auto& s : m_shells) FemSolidSurface::RecordFace(m_faces, s.data(), s[3] == kNoVtkPoint ? 3 : 4, false);
            m_shells.clear();
        }
        for (const auto& [key, f] : m_faces) {
            if (f.solidCount == 1 || (f.solidCount == 0 && f.isShell)) Emit(mesh, f.orig, f.n);
        }
        for (const auto& [key, ring] : m_large) Emit(mesh, ring.data(), ring.size());
        for (const auto& s : m_shells) Emit(mesh, s.data(), s[3] == kNoVtkPoint ? 3 : 4);
        for (const auto& s : m_rings) Emit(mesh, s.data(), s.size());

        // The size of the whole decides how thick lines and points are drawn
        Vec3f lo = { 1e30f, 1e30f, 1e30f }, hi = { -1e30f, -1e30f, -1e30f };
        const auto grow = [&](const Vec3f& p) {
            lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) };
            hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) };
        };
        for (size_t i = firstVertex; i < mesh.vertices.size(); ++i) grow(mesh.vertices[i]);
        for (const auto& [a, b] : m_lines) { grow(m_points[a]); grow(m_points[b]); }
        for (const uint32_t i : m_dots) grow(m_points[i]);
        const float span = std::max({ hi.x - lo.x, hi.y - lo.y, hi.z - lo.z });
        if (!m_lines.empty()) {
            std::unordered_set<uint64_t> edges;                 // of the faces: there a line adds nothing
            const auto key = [](uint32_t a, uint32_t b) { return static_cast<uint64_t>(std::min(a, b)) << 32 | std::max(a, b); };
            if (mesh.tris.size() > firstTri) {
                std::vector<uint32_t> back(mesh.vertices.size(), kNoVtkPoint);
                for (size_t i = 0; i < m_place.size(); ++i) if (m_place[i] != kNoVtkPoint) back[m_place[i]] = static_cast<uint32_t>(i);
                for (size_t t = firstTri; t < mesh.tris.size(); ++t) {
                    const MeshTriangle& x = mesh.tris[t];
                    const uint32_t a = back[x.i0], b = back[x.i1], c = back[x.i2];
                    edges.insert(key(a, b));
                    edges.insert(key(b, c));
                    edges.insert(key(c, a));
                }
            }
            const float thick = span * 0.008f / std::clamp(std::sqrt(static_cast<float>(m_lines.size()) / 400.0f), 1.0f, 5.0f);
            for (size_t i = 0; i < std::min<size_t>(m_lines.size(), 500000); ++i) {
                const auto [a, b] = m_lines[i];
                if (a != b && !edges.count(key(a, b))) Strut(mesh, m_points[a], m_points[b], thick);
            }
        }
        if (!m_dots.empty()) {
            std::vector<bool> used(m_points.size(), false);
            for (size_t i = 0; i < m_place.size(); ++i) used[i] = m_place[i] != kNoVtkPoint;
            for (const auto& [a, b] : m_lines) used[a] = used[b] = true;
            std::vector<uint32_t> alone;
            for (const uint32_t i : m_dots) if (!used[i]) { used[i] = true; alone.push_back(i); }
            const size_t step = std::max<size_t>(1, (alone.size() + 199999) / 200000);
            const float r = span > 0.0f ? span * 0.018f / std::clamp(std::cbrt(static_cast<float>(alone.size()) / 50.0f), 1.0f, 12.0f) : 0.02f;
            for (size_t i = 0; i < alone.size(); i += step) Dot(mesh, m_points[alone[i]], r);
        }
    }

private:
    struct RingHash {
        size_t operator()(const std::vector<uint32_t>& r) const noexcept { uint64_t h = 1469598103934665603ULL; for (const uint32_t i : r) h = (h ^ i) * 1099511628211ULL; return static_cast<size_t>(h ^ (h >> 32)); }
    };
    const std::vector<Vec3f>& m_points;
    // Faces of solids which were met once so far: a face between two solids is not seen
    FemSolidSurface::FaceMap m_faces;
    std::unordered_map<std::vector<uint32_t>, std::vector<uint32_t>, RingHash> m_large;
    std::vector<std::array<uint32_t, 4>> m_shells;
    std::vector<std::vector<uint32_t>> m_rings;
    std::vector<std::pair<uint32_t, uint32_t>> m_lines;
    std::vector<uint32_t> m_dots, m_place;

    // Whether m lies nearer to the middle of a and b than to either of them
    bool Between(uint32_t m, uint32_t a, uint32_t b) const {
        const Vec3f &p = m_points[m], &q = m_points[a], &r = m_points[b];
        const auto far2 = [](double x, double y, double z) { return x * x + y * y + z * z; };
        return far2(p.x - (q.x + r.x) / 2.0, p.y - (q.y + r.y) / 2.0, p.z - (q.z + r.z) / 2.0) < 0.1 * far2(q.x - r.x, q.y - r.y, q.z - r.z);
    }
    void Newell(const uint32_t* v, size_t n, double normal[3]) const {
        normal[0] = normal[1] = normal[2] = 0.0;
        const Vec3f& o = m_points[v[0]];
        for (size_t k = 1; k + 1 < n; ++k) {
            const Vec3f &a = m_points[v[k]], &b = m_points[v[k + 1]];
            const double u[3] = { double(a.x) - o.x, double(a.y) - o.y, double(a.z) - o.z }, w[3] = { double(b.x) - o.x, double(b.y) - o.y, double(b.z) - o.z };
            normal[0] += u[1] * w[2] - u[2] * w[1];
            normal[1] += u[2] * w[0] - u[0] * w[2];
            normal[2] += u[0] * w[1] - u[1] * w[0];
        }
    }
    void Polygon(const uint32_t* v, size_t n, bool solid) {
        while (n > 3 && v[n - 1] == v[0]) --n;
        if (n < 3) return;
        if (!solid) {
            if (n > 4) m_rings.emplace_back(v, v + n);
            else m_shells.push_back({ v[0], v[1], v[2], n == 4 ? v[3] : kNoVtkPoint });
            return;
        }
        if (n <= 4) {
            FemSolidSurface::FaceKey key;
            key.n = static_cast<uint8_t>(n);
            std::copy(v, v + n, key.v);
            std::sort(key.v, key.v + n);
            for (size_t i = 1; i < n; ++i) if (key.v[i] == key.v[i - 1]) { Folded(v, n); return; }
            const auto [it, fresh] = m_faces.try_emplace(key);
            if (!fresh) { m_faces.erase(it); return; }
            it->second.n = key.n;
            it->second.solidCount = 1;
            std::copy(v, v + n, it->second.orig);
            return;
        }
        std::vector<uint32_t> key(v, v + n);
        std::sort(key.begin(), key.end());
        const auto [it, fresh] = m_large.try_emplace(std::move(key));
        if (fresh) it->second.assign(v, v + n); else m_large.erase(it);
    }
    // Solids with fewer corners than their kind has name one of them twice: four corners become a triangle
    void Folded(const uint32_t* v, size_t n) {
        uint32_t t[4];
        size_t k = 0;
        for (size_t i = 0; i < n; ++i) if (v[i] != v[(i + 1) % n]) t[k++] = v[i];
        if (n == 4 && k == 3) Polygon(t, 3, true);
    }
    // A face with three or four corners c and the middle points m of its sides, as far as there are any
    void Face(const uint32_t* c, const uint32_t* m, size_t n, bool solid) {
        const auto poly = [&](std::initializer_list<uint32_t> p) { Polygon(p.begin(), p.size(), solid); };
        const bool all = m[0] != kNoVtkPoint && m[1] != kNoVtkPoint && m[2] != kNoVtkPoint && (n == 3 || m[3] != kNoVtkPoint);
        if (n == 3 && all) {
            poly({ c[0], m[0], m[2] });
            poly({ m[0], c[1], m[1] });
            poly({ m[2], m[1], c[2] });
            poly({ m[0], m[1], m[2] });
        } else if (n == 4 && all) {
            poly({ c[0], m[0], m[3] });
            poly({ m[0], c[1], m[1] });
            poly({ m[1], c[2], m[2] });
            poly({ m[2], c[3], m[3] });
            poly({ m[0], m[1], m[2], m[3] });
        } else if (n == 4 && m[0] != kNoVtkPoint && m[2] != kNoVtkPoint) {
            poly({ c[0], m[0], m[2], c[3] });
            poly({ m[0], c[1], c[2], m[2] });
        } else if (n == 4 && m[1] != kNoVtkPoint && m[3] != kNoVtkPoint) {
            poly({ c[0], c[1], m[1], m[3] });
            poly({ m[3], m[1], c[2], c[3] });
        } else {
            Polygon(c, n, solid);
        }
    }
    uint32_t Place(LoadedMesh3D& mesh, uint32_t i) {
        if (m_place.empty()) m_place.assign(m_points.size(), kNoVtkPoint);
        if (m_place[i] == kNoVtkPoint) { m_place[i] = static_cast<uint32_t>(mesh.vertices.size()); mesh.vertices.push_back(m_points[i]); }
        return m_place[i];
    }
    void Emit(LoadedMesh3D& mesh, const uint32_t* v, size_t n) {
        const uint32_t a = Place(mesh, v[0]), b = Place(mesh, v[1]), c = Place(mesh, v[2]);
        if (n == 3) { mesh.tris.push_back({ a, b, c, {} }); return; }
        // Flat on the axis it faces most; a polygon with a dent needs its ears cut
        double normal[3];
        Newell(v, n, normal);
        const double ax = std::fabs(normal[0]), ay = std::fabs(normal[1]), az = std::fabs(normal[2]);
        const int drop = ax >= ay && ax >= az ? 0 : ay >= az ? 1 : 2;
        const auto flat = [&](uint32_t i) -> std::pair<float, float> { const Vec3f& p = m_points[i]; return drop == 0 ? std::make_pair(p.y, p.z) : drop == 1 ? std::make_pair(p.z, p.x) : std::make_pair(p.x, p.y); };
        bool dent = false;
        for (size_t k = 0; k < n && !dent; ++k) {
            const auto p = flat(v[k]), q = flat(v[(k + 1) % n]), r = flat(v[(k + 2) % n]);
            const double turn = (double(q.first) - p.first) * (double(r.second) - q.second) - (double(q.second) - p.second) * (double(r.first) - q.first);
            dent = turn * normal[drop] < -1e-9 * normal[drop] * normal[drop];
        }
        if (dent && n <= 4096) {
            std::vector<std::pair<float, float>> ring;
            std::vector<uint32_t> places;
            for (size_t k = 0; k < n; ++k) { ring.push_back(flat(v[k])); places.push_back(Place(mesh, v[k])); }
            const size_t before = mesh.tris.size();
            MeshBuild3D::EarClip2DWithHoles(ring, places, {}, {}, false, mesh.tris);
            if (mesh.tris.size() - before == n - 2) return;
            mesh.tris.resize(before);
        }
        for (size_t k = 1; k + 1 < n; ++k) mesh.tris.push_back({ a, Place(mesh, v[k]), Place(mesh, v[k + 1]), {} });
    }
    static void Strut(LoadedMesh3D& mesh, const Vec3f& a, const Vec3f& b, float r) {
        const Vec3f d = { b.x - a.x, b.y - a.y, b.z - a.z };
        const float len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        if (!(len > 0.0f)) return;
        // The shared builder knows nothing shorter than 0.000001
        if (len > 1e-5f) { MeshBuild3D::EmitEdgeStrut(mesh, a, b, r); return; }
        const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
        mesh.vertices.insert(mesh.vertices.end(), { a, b, { b.x + r, b.y + r, b.z } });
        mesh.tris.push_back({ base, base + 1, base + 2, {} });
    }
    static void Dot(LoadedMesh3D& mesh, const Vec3f& p, float r) {
        const uint32_t b = static_cast<uint32_t>(mesh.vertices.size());
        mesh.vertices.insert(mesh.vertices.end(), { { p.x, p.y + r, p.z }, { p.x + r, p.y - r, p.z + r }, { p.x - r, p.y - r, p.z + r }, { p.x, p.y - r, p.z - r } });
        mesh.tris.insert(mesh.tris.end(), { { b, b + 1, b + 2, {} }, { b, b + 2, b + 3, {} }, { b, b + 3, b + 1, {} }, { b + 1, b + 3, b + 2, {} } });
    }
};

struct VtkCellList {
    std::vector<size_t> offsets; // size = numCells + 1
    std::vector<uint32_t> conn;
    size_t Count() const { return offsets.empty() ? 0 : offsets.size() - 1; }
};

// ---------------------------------------------------------------------------------------------------- regular grids

// The outside of a grid of nx * ny * nz points, or the sheet it is when it is flat
template <typename PosFn>
inline void EmitStructuredBoundaryVtk(LoadedMesh3D& mesh, size_t nx, size_t ny, size_t nz, PosFn&& getPos) {
    const auto sheet = [&](size_t nu, size_t nv, auto&& at, bool flip) {
        const auto picked = [](size_t n) {
            const size_t step = std::max<size_t>(1, (n - 1 + 511) / 512);
            std::vector<size_t> list;
            for (size_t i = 0; i < n; i += step) list.push_back(i);
            if (list.back() != n - 1) list.push_back(n - 1);
            return list;
        };
        const std::vector<size_t> us = picked(nu), vs = picked(nv);
        std::vector<uint32_t> place(us.size() * vs.size(), kNoVtkPoint);
        for (size_t v = 0; v < vs.size(); ++v)
            for (size_t u = 0; u < us.size(); ++u) {
                const Vec3f p = at(us[u], vs[v]);
                if (!IsFinite(p)) continue;
                place[v * us.size() + u] = static_cast<uint32_t>(mesh.vertices.size());
                mesh.vertices.push_back(p);
            }
        for (size_t v = 0; v + 1 < vs.size(); ++v)
            for (size_t u = 0; u + 1 < us.size(); ++u) {
                const uint32_t a = place[v * us.size() + u], b = place[v * us.size() + u + 1], c = place[(v + 1) * us.size() + u + 1], d = place[(v + 1) * us.size() + u];
                if (a == kNoVtkPoint || c == kNoVtkPoint) continue;
                if (b != kNoVtkPoint) mesh.tris.push_back({ a, flip ? c : b, flip ? b : c, {} });
                if (d != kNoVtkPoint) mesh.tris.push_back({ a, flip ? d : c, flip ? c : d, {} });
            }
    };
    if (nz == 1 && nx >= 2 && ny >= 2) {
        sheet(nx, ny, [&](size_t i, size_t j) { return getPos(i, j, 0); }, false);
    } else if (ny == 1 && nx >= 2 && nz >= 2) {
        sheet(nx, nz, [&](size_t i, size_t k) { return getPos(i, 0, k); }, true);
    } else if (nx == 1 && ny >= 2 && nz >= 2) {
        sheet(ny, nz, [&](size_t j, size_t k) { return getPos(0, j, k); }, false);
    } else if (nx >= 2 && ny >= 2 && nz >= 2) {
        sheet(nx, ny, [&](size_t i, size_t j) { return getPos(i, j, 0); }, true);
        sheet(nx, ny, [&](size_t i, size_t j) { return getPos(i, j, nz - 1); }, false);
        sheet(nx, nz, [&](size_t i, size_t k) { return getPos(i, 0, k); }, false);
        sheet(nx, nz, [&](size_t i, size_t k) { return getPos(i, ny - 1, k); }, true);
        sheet(ny, nz, [&](size_t j, size_t k) { return getPos(0, j, k); }, true);
        sheet(ny, nz, [&](size_t j, size_t k) { return getPos(nx - 1, j, k); }, false);
    }
}

// The coordinate at a place between the lines of a grid with free distances
inline double EvalRectilinearCoordVtk(const std::vector<double>& arr, size_t n, double g) {
    n = std::min(n, arr.size());
    if (n == 0) return g;
    if (n == 1) return arr[0];
    if (g <= 0.0) return arr[0] + g * (arr[1] - arr[0]);
    if (g >= static_cast<double>(n - 1)) return arr[n - 1] + (g - static_cast<double>(n - 1)) * (arr[n - 1] - arr[n - 2]);
    const size_t i = static_cast<size_t>(g);
    const double f = g - static_cast<double>(i);
    return arr[i] * (1.0 - f) + arr[i + 1] * f;
}

// Values on the points or in the cells of a regular grid, gathered in blocks when there are more than can be shown
class VtkVolume {
public:
    // How many values lie along the axes; cells: they belong to the cells between the points
    VtkVolume(size_t nx, size_t ny, size_t nz, bool cells) : m_n{ nx, ny, nz }, m_cells(cells) {
        const bool flat = Flat();
        for (int k = 0; k < 3; ++k) {
            m_step[k] = std::max<size_t>(1, (m_n[k] + (flat ? 511 : 159)) / (flat ? 512 : 160));
            m_m[k] = (m_n[k] + m_step[k] - 1) / m_step[k];
        }
        m_sum.assign(m_m[0] * m_m[1] * m_m[2], 0.0f);
        m_count.assign(m_sum.size(), 0);
    }
    size_t Row(size_t y, size_t z) const { return ((z / m_step[2]) * m_m[1] + y / m_step[1]) * m_m[0]; }
    void Set(size_t row, size_t x, double v) {
        if (!std::isfinite(v)) return;
        const size_t i = row + (m_step[0] == 1 ? x : x / m_step[0]);
        m_sum[i] += static_cast<float>(v);
        ++m_count[i];
        m_low = std::min(m_low, v);
        m_high = std::max(m_high, v);
        if (m_labels.size() <= 32 && (m_labels.empty() || v != m_last)) { m_labels.insert(v); m_last = v; }
    }
    bool Flat() const { return !m_cells && (m_n[0] == 1 || m_n[1] == 1 || m_n[2] == 1); }

    // A surface through the values; at(x, y, z) turns a place in the grid, counted in points, into space
    template <typename At>
    bool EmitSurface(LoadedMesh3D& mesh, const VtkValues& what, At&& at, std::wstring& said) {
        if (!(m_high > m_low) || !std::isfinite(m_high - m_low) || Flat()) return false;
        std::vector<float> v(m_sum.size());
        for (size_t i = 0; i < v.size(); ++i) v[i] = m_count[i] ? m_sum[i] / static_cast<float>(m_count[i]) : static_cast<float>(m_low);
        const auto [lo, hi] = std::minmax_element(v.begin(), v.end());
        const double low = *lo, high = *hi;
        if (!(high > low)) return false;
        double level = MarchingCubes::OtsuThreshold(v, low, high);
        const std::string n = ToLowerVtk(what.name);
        const auto has = [&](const char* t) { return n.find(t) != std::string::npos; };
        if (low < 0.0 && high > 0.0 && (has("sdf") || has("distance") || has("levelset") || has("level_set") || has("level set") || n == "phi")) level = 0.0;
        else if (what.Whole() && m_labels.size() <= 32 && *m_labels.begin() == 0.0) level = 0.5 * *std::next(m_labels.begin());   // parts with a number each
        const float around = static_cast<float>(level == 0.0 && low < 0.0 ? high : low - 0.25 * (high - low));
        // For distances the inside is below the level, else above
        const bool inside = level == 0.0 && low < 0.0;
        if (inside) for (float& x : v) x = -x;
        const auto place = [&](double x, double y, double z) -> Vec3f {
            const double g[3] = { x, y, z };
            double p[3];
            for (int k = 0; k < 3; ++k) {
                const double half = m_cells ? 0.5 : 0.0;        // a cell reaches as far around its middle
                p[k] = std::clamp(g[k] * static_cast<double>(m_step[k]) + (static_cast<double>(m_step[k]) - 1.0) / 2.0, -half, static_cast<double>(m_n[k]) - 1.0 + half) + half;
            }
            return at(p[0], p[1], p[2]);
        };
        const Vec3f o = at(0, 0, 0), a = at(1, 0, 0), b = at(0, 1, 0), c = at(0, 0, 1);
        const double u[3] = { double(a.x) - o.x, double(a.y) - o.y, double(a.z) - o.z }, w[3] = { double(b.x) - o.x, double(b.y) - o.y, double(b.z) - o.z }, q[3] = { double(c.x) - o.x, double(c.y) - o.y, double(c.z) - o.z };
        const bool mirrored = u[0] * (w[1] * q[2] - w[2] * q[1]) - u[1] * (w[0] * q[2] - w[2] * q[0]) + u[2] * (w[0] * q[1] - w[1] * q[0]) < 0.0;
        const size_t before = mesh.tris.size();
        if (m_cells && m_labels.size() <= 32) Blocks(mesh, v, static_cast<float>(inside ? 0.0 : level), at, mirrored);
        else MarchingCubes::Extract(v, m_m[0], m_m[1], m_m[2], static_cast<float>(inside ? 0.0 : level), inside ? -around : around, place, mirrored, mesh);
        if (mesh.tris.size() == before) return false;
        wchar_t t[64];
        swprintf_s(t, L" at %.4g", level);
        said = (what.name.empty() ? std::wstring(L"surface") : PathUtils::Utf8ToWide(what.name)) + t;
        return true;
    }

    // A flat grid as a sheet, raised by its values
    template <typename At>
    void EmitSheet(LoadedMesh3D& mesh, size_t nx, size_t ny, size_t nz, At&& at) const {
        const Vec3f o = at(0, 0, 0), e = at(double(nx) - 1.0, double(ny) - 1.0, double(nz) - 1.0);
        const double span = std::max({ std::fabs(double(e.x) - o.x), std::fabs(double(e.y) - o.y), std::fabs(double(e.z) - o.z) });
        const double range = m_high > m_low ? m_high - m_low : 0.0;
        const bool heights = !m_cells && range > 0.0 && std::isfinite(range) && m_n[0] == nx && m_n[1] == ny && m_n[2] == nz;
        // Values in other units would make it a spike or a plain sheet
        const bool scaled = range > 5.0 * span || range < 0.01 * span;
        const int axis = nz == 1 ? 2 : ny == 1 ? 1 : 0;
        EmitStructuredBoundaryVtk(mesh, nx, ny, nz, [&](size_t i, size_t j, size_t k) -> Vec3f {
            Vec3f p = at(double(i), double(j), double(k));
            if (!heights) return p;
            const size_t s = ((k / m_step[2]) * m_m[1] + j / m_step[1]) * m_m[0] + i / m_step[0];
            const double v = m_count[s] ? m_sum[s] / static_cast<double>(m_count[s]) : m_low;
            const float up = static_cast<float>(scaled ? (v - m_low) * 0.25 * span / range : v);
            (axis == 2 ? p.z : axis == 1 ? p.y : p.x) += up;
            return p;
        });
    }

private:
    size_t m_n[3], m_step[3] = { 1, 1, 1 }, m_m[3] = { 1, 1, 1 };
    bool m_cells;
    std::vector<float> m_sum;
    std::vector<uint32_t> m_count;
    double m_low = 1e300, m_high = -1e300, m_last = 0.0;
    std::set<double> m_labels;

    // Cells with a number of their part keep their own faces
    template <typename At>
    void Blocks(LoadedMesh3D& mesh, const std::vector<float>& v, float level, At&& at, bool mirrored) const {
        std::unordered_map<size_t, uint32_t> corners;
        const auto on = [&](size_t x, size_t y, size_t z) { return x < m_m[0] && y < m_m[1] && z < m_m[2] && v[(z * m_m[1] + y) * m_m[0] + x] >= level; };
        const auto corner = [&](const size_t c[3]) {
            const auto [it, fresh] = corners.try_emplace((c[2] * (m_m[1] + 1) + c[1]) * (m_m[0] + 1) + c[0], static_cast<uint32_t>(mesh.vertices.size()));
            if (fresh) mesh.vertices.push_back(at(double(std::min(c[0] * m_step[0], m_n[0])), double(std::min(c[1] * m_step[1], m_n[1])), double(std::min(c[2] * m_step[2], m_n[2]))));
            return it->second;
        };
        for (size_t z = 0; z < m_m[2]; ++z)
            for (size_t y = 0; y < m_m[1]; ++y)
                for (size_t x = 0; x < m_m[0]; ++x) {
                    if (!on(x, y, z)) continue;
                    for (int side = 0; side < 6; ++side) {
                        const int k = side / 2, a = (k + 1) % 3, b = (k + 2) % 3;
                        const bool up = side % 2 != 0;
                        size_t c[3] = { x, y, z };
                        c[k] += up ? 1 : static_cast<size_t>(-1);   // below the first one it is no place in the grid
                        if (on(c[0], c[1], c[2])) continue;
                        size_t q[3] = { x, y, z };
                        q[k] += up ? 1 : 0;
                        uint32_t p[4];
                        p[0] = corner(q); ++q[a];
                        p[1] = corner(q); ++q[b];
                        p[2] = corner(q); --q[a];
                        p[3] = corner(q);
                        if (up == mirrored) std::swap(p[1], p[3]);
                        mesh.tris.push_back({ p[0], p[1], p[2], {} });
                        mesh.tris.push_back({ p[0], p[2], p[3], {} });
                    }
                }
    }
};

// The values of a regular grid of nx * ny * nz points as a whole
class VtkGridValues {
public:
    explicit VtkGridValues(const size_t n[3]) : m_n{ n[0], n[1], n[2] } {}
    static size_t Cells(size_t n) { return n > 1 ? n - 1 : 1; }

    // The values of a part which starts at `from` and has `part` points along the axes
    bool Fill(bool cells, const VtkValues& v, const size_t from[3], const size_t part[3]) {
        size_t n[3], whole[3], count = 1;
        const size_t have = v.Tuples();
        for (int k = 0; k < 3; ++k) {
            n[k] = cells ? Cells(part[k]) : part[k];
            whole[k] = cells ? Cells(m_n[k]) : m_n[k];
            if (from[k] >= whole[k] || n[k] > whole[k] - from[k]) return false;
            if (n[k] == 0 || count > have / n[k]) return false;
            count *= n[k];
        }
        std::unique_ptr<VtkVolume>& to = m_part[cells];
        if (!to) { to = std::make_unique<VtkVolume>(whole[0], whole[1], whole[2], cells); m_what[cells].name = v.name; m_what[cells].kind = v.kind; }
        size_t i = 0;
        for (size_t z = 0; z < n[2]; ++z)
            for (size_t y = 0; y < n[1]; ++y) {
                const size_t row = to->Row(from[1] + y, from[2] + z);
                for (size_t x = 0; x < n[0]; ++x) to->Set(row, from[0] + x, v.Scalar(i++));
            }
        return true;
    }
    bool Fill(bool cells, const VtkValues& v) { const size_t zero[3] = { 0, 0, 0 }; return Fill(cells, v, zero, m_n); }
    const std::string& Name(bool cells) const { return m_what[cells].name; }

    // Draws what there is; the text says which values at which level
    template <typename At>
    std::wstring Emit(LoadedMesh3D& mesh, At&& at) {
        std::wstring said;
        const bool solid = m_n[0] > 1 && m_n[1] > 1 && m_n[2] > 1;
        for (int c = 0; solid && c < 2; ++c) if (m_part[c] && m_part[c]->EmitSurface(mesh, m_what[c], at, said)) return said;
        if (!solid && m_part[0]) { m_part[0]->EmitSheet(mesh, m_n[0], m_n[1], m_n[2], at); return said; }
        EmitStructuredBoundaryVtk(mesh, m_n[0], m_n[1], m_n[2], [&](size_t i, size_t j, size_t k) { return at(double(i), double(j), double(k)); });
        return said;
    }

private:
    size_t m_n[3];
    std::unique_ptr<VtkVolume> m_part[2];
    VtkValues m_what[2];
};

} // namespace DetailVtk
} // namespace Formats
