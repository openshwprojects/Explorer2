#pragma once
// PointCloudGlyphs.h — Float reads, half floats, and the spheres, points and struts that point clouds and molecules are drawn with
// Part of MeshFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailMeshSciCad {

using ::Explorer2::ByteIO::RdU16LE;
using ::Explorer2::ByteIO::RdU32LE;
using ::Explorer2::ByteIO::RdU64LE;
using ::Explorer2::ByteIO::RdU16BE;
using ::Explorer2::ByteIO::RdU32BE;
using ::Explorer2::ByteIO::RdU64BE;
inline float RdF32LE(const uint8_t* p) { return ::Explorer2::ByteIO::RdFiniteF32LE(p); }
// float loads that take a non-finite value as 0 (ByteIO.h)
inline float RdF32BE(const uint8_t* p) { return ::Explorer2::ByteIO::RdFiniteF32BE(p); }
inline double RdF64LE(const uint8_t* p) { return ::Explorer2::ByteIO::RdFiniteF64LE(p); }

inline float HalfToFloat(uint16_t h) {
    float f = ::Explorer2::ByteIO::HalfToFloat(h);
    return std::isfinite(f) ? f : 0.0f; // this reader maps Inf/NaN halves to 0
}

inline void AddOctaSphere(LoadedMesh3D& mesh, float cx, float cy, float cz, float r) {
    uint32_t b = static_cast<uint32_t>(mesh.vertices.size());
    mesh.vertices.push_back({ cx + r, cy,     cz     });
    mesh.vertices.push_back({ cx - r, cy,     cz     });
    mesh.vertices.push_back({ cx,     cy + r, cz     });
    mesh.vertices.push_back({ cx,     cy - r, cz     });
    mesh.vertices.push_back({ cx,     cy,     cz + r });
    mesh.vertices.push_back({ cx,     cy,     cz - r });
    static const uint32_t f[8][3] = {
        {0,2,4}, {4,2,1}, {1,2,5}, {5,2,0},
        {4,3,0}, {1,3,4}, {5,3,1}, {0,3,5}
    };
    for (int i = 0; i < 8; ++i) {
        mesh.tris.push_back({ b + f[i][0], b + f[i][1], b + f[i][2], {} });
    }
}

inline void AddPointTetra(LoadedMesh3D& mesh, Vec3f p, float r) {
    uint32_t b = static_cast<uint32_t>(mesh.vertices.size());
    mesh.vertices.push_back({ p.x,     p.y + r, p.z     });
    mesh.vertices.push_back({ p.x + r, p.y - r, p.z + r });
    mesh.vertices.push_back({ p.x - r, p.y - r, p.z + r });
    mesh.vertices.push_back({ p.x,     p.y - r, p.z - r });
    mesh.tris.push_back({ b + 0, b + 1, b + 2, {} });
    mesh.tris.push_back({ b + 0, b + 2, b + 3, {} });
    mesh.tris.push_back({ b + 0, b + 3, b + 1, {} });
    mesh.tris.push_back({ b + 1, b + 3, b + 2, {} });
}

inline void AddStrut3D(LoadedMesh3D& mesh, Vec3f p0, Vec3f p1, float radius) {
    Vec3f d = { p1.x - p0.x, p1.y - p0.y, p1.z - p0.z };
    float len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (len < 1e-5f) return;
    Vec3f u = (std::fabs(d.y) < 0.9f * len) ? Vec3f{ 0.0f, 1.0f, 0.0f } : Vec3f{ 1.0f, 0.0f, 0.0f };
    Vec3f n1 = { d.y * u.z - d.z * u.y, d.z * u.x - d.x * u.z, d.x * u.y - d.y * u.x };
    float n1L = std::sqrt(n1.x * n1.x + n1.y * n1.y + n1.z * n1.z);
    if (n1L < 1e-6f) return;
    n1.x = (n1.x / n1L) * radius; n1.y = (n1.y / n1L) * radius; n1.z = (n1.z / n1L) * radius;
    Vec3f n2 = { d.y * n1.z - d.z * n1.y, d.z * n1.x - d.x * n1.z, d.x * n1.y - d.y * n1.x };
    float n2L = std::sqrt(n2.x * n2.x + n2.y * n2.y + n2.z * n2.z);
    if (n2L > 1e-6f) { n2.x = (n2.x / n2L) * radius; n2.y = (n2.y / n2L) * radius; n2.z = (n2.z / n2L) * radius; }

    uint32_t b = static_cast<uint32_t>(mesh.vertices.size());
    Vec3f offs[4] = { n1, n2, { -n1.x, -n1.y, -n1.z }, { -n2.x, -n2.y, -n2.z } };
    for (int i = 0; i < 4; ++i) mesh.vertices.push_back({ p0.x + offs[i].x, p0.y + offs[i].y, p0.z + offs[i].z });
    for (int i = 0; i < 4; ++i) mesh.vertices.push_back({ p1.x + offs[i].x, p1.y + offs[i].y, p1.z + offs[i].z });
    for (uint32_t i = 0; i < 4; ++i) {
        uint32_t ni = (i + 1) & 3u;
        mesh.tris.push_back({ b + i, b + ni, b + 4 + ni, {} });
        mesh.tris.push_back({ b + i, b + 4 + ni, b + 4 + i, {} });
    }
}

inline float ComputePointCloudSpan(const std::vector<Vec3f>& pts) {
    if (pts.empty()) return 1.0f;
    Vec3f mn = pts[0], mx = pts[0];
    for (const auto& p : pts) {
        mn.x = std::min(mn.x, p.x); mn.y = std::min(mn.y, p.y); mn.z = std::min(mn.z, p.z);
        mx.x = std::max(mx.x, p.x); mx.y = std::max(mx.y, p.y); mx.z = std::max(mx.z, p.z);
    }
    return std::max({ mx.x - mn.x, mx.y - mn.y, mx.z - mn.z, 1e-3f });
}

} // namespace DetailMeshSciCad

} // namespace Formats
