#pragma once
// GodotResourceCommon.h — Godot resources: binary reads, transforms, primitive meshes, surface arrays and header checks
// Part of MeshFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace GodotDetail {

// loads in the resource's byte order (ByteIO.h)
inline uint16_t GdU16(const uint8_t* p, bool be) { return ::Explorer2::ByteIO::RdU16(p, be); }

inline uint32_t GdU32(const uint8_t* p, bool be) { return ::Explorer2::ByteIO::RdU32(p, be); }

inline uint64_t GdU64(const uint8_t* p, bool be) {
    if (be) return (static_cast<uint64_t>(GdU32(p, true)) << 32) | GdU32(p + 4, true);
    return static_cast<uint64_t>(GdU32(p, false)) | (static_cast<uint64_t>(GdU32(p + 4, false)) << 32);
}

inline float GdF32(const uint8_t* p, bool be) {
    uint32_t u = GdU32(p, be);
    float f = 0.0f;
    std::memcpy(&f, &u, 4);
    return f;
}

inline double GdF64(const uint8_t* p, bool be) {
    uint64_t u = GdU64(p, be);
    double d = 0.0;
    std::memcpy(&d, &u, 8);
    return d;
}

inline bool DecodeBase64Bytes(std::string_view b64, std::vector<uint8_t>& out) {
    return ::Explorer2::Base64::Decode(b64, out, ::Explorer2::Base64::Mode::Strict);
}

struct GdXform3D {
    // Godot Transform3D: 3x3 basis columns/rows (xx, xy, xz, yx, yy, yz, zx, zy, zz) + origin (ox, oy, oz)
    // In Godot's text/binary serialization: Transform3D(basis.rows[0].x, rows[0].y, rows[0].z, rows[1]..., rows[2]..., origin.x, origin.y, origin.z)
    float m[3][4] = {
        { 1.0f, 0.0f, 0.0f, 0.0f },
        { 0.0f, 1.0f, 0.0f, 0.0f },
        { 0.0f, 0.0f, 1.0f, 0.0f }
    };

    static GdXform3D From12Floats(const float f[12]) {
        GdXform3D xf{};
        // Godot Transform3D constructor in .tscn/.tres takes (x_axis.x, x_axis.y, x_axis.z, y_axis.x, y_axis.y, y_axis.z, z_axis.x, z_axis.y, z_axis.z, origin.x, origin.y, origin.z)
        xf.m[0][0] = f[0]; xf.m[1][0] = f[1]; xf.m[2][0] = f[2];
        xf.m[0][1] = f[3]; xf.m[1][1] = f[4]; xf.m[2][1] = f[5];
        xf.m[0][2] = f[6]; xf.m[1][2] = f[7]; xf.m[2][2] = f[8];
        xf.m[0][3] = f[9]; xf.m[1][3] = f[10]; xf.m[2][3] = f[11];
        return xf;
    }

    static GdXform3D Mul(const GdXform3D& a, const GdXform3D& b) {
        GdXform3D c{};
        for (int r = 0; r < 3; ++r) {
            for (int col = 0; col < 3; ++col) {
                c.m[r][col] = a.m[r][0] * b.m[0][col] + a.m[r][1] * b.m[1][col] + a.m[r][2] * b.m[2][col];
            }
            c.m[r][3] = a.m[r][0] * b.m[0][3] + a.m[r][1] * b.m[1][3] + a.m[r][2] * b.m[2][3] + a.m[r][3];
        }
        return c;
    }

    Vec3f Apply(const Vec3f& v) const {
        return {
            m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z + m[0][3],
            m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z + m[1][3],
            m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z + m[2][3]
        };
    }
};

struct GdLocalMesh {
    std::vector<Vec3f> verts;
    std::vector<std::array<uint32_t, 3>> tris;
    bool empty() const { return verts.empty() || tris.empty(); }
};

inline void BuildBoxPrimitive(float sx, float sy, float sz, GdLocalMesh& out) {
    float hx = std::max(0.001f, sx * 0.5f);
    float hy = std::max(0.001f, sy * 0.5f);
    float hz = std::max(0.001f, sz * 0.5f);
    uint32_t b = static_cast<uint32_t>(out.verts.size());
    out.verts.push_back({ -hx, -hy, -hz });
    out.verts.push_back({  hx, -hy, -hz });
    out.verts.push_back({  hx,  hy, -hz });
    out.verts.push_back({ -hx,  hy, -hz });
    out.verts.push_back({ -hx, -hy,  hz });
    out.verts.push_back({  hx, -hy,  hz });
    out.verts.push_back({  hx,  hy,  hz });
    out.verts.push_back({ -hx,  hy,  hz });
    static const uint32_t kBoxTris[12][3] = {
        {0,2,1}, {0,3,2}, {4,5,6}, {4,6,7},
        {0,1,5}, {0,5,4}, {2,3,7}, {2,7,6},
        {1,2,6}, {1,6,5}, {3,0,4}, {3,4,7}
    };
    for (const auto& t : kBoxTris) out.tris.push_back({ b + t[0], b + t[1], b + t[2] });
}

inline void BuildCylinderOrConePrimitive(float topR, float botR, float height, int segs, GdLocalMesh& out) {
    segs = std::clamp(segs, 6, 48);
    float hh = std::max(0.001f, height * 0.5f);
    topR = std::max(0.0f, topR);
    botR = std::max(0.0f, botR);
    uint32_t b = static_cast<uint32_t>(out.verts.size());
    for (int i = 0; i < segs; ++i) {
        float a = (6.2831853f * static_cast<float>(i)) / static_cast<float>(segs);
        float ca = std::cos(a), sa = std::sin(a);
        out.verts.push_back({ ca * botR, -hh, sa * botR });
        out.verts.push_back({ ca * topR,  hh, sa * topR });
    }
    uint32_t botC = static_cast<uint32_t>(out.verts.size());
    out.verts.push_back({ 0.0f, -hh, 0.0f });
    uint32_t topC = static_cast<uint32_t>(out.verts.size());
    out.verts.push_back({ 0.0f,  hh, 0.0f });
    for (int i = 0; i < segs; ++i) {
        int ni = (i + 1) % segs;
        uint32_t b0 = b + static_cast<uint32_t>(i * 2);
        uint32_t t0 = b0 + 1;
        uint32_t b1 = b + static_cast<uint32_t>(ni * 2);
        uint32_t t1 = b1 + 1;
        if (botR > 1e-4f || topR > 1e-4f) {
            if (botR > 1e-4f) out.tris.push_back({ b0, b1, t1 });
            if (topR > 1e-4f) out.tris.push_back({ b0, t1, t0 });
        }
        if (botR > 1e-4f) out.tris.push_back({ botC, b1, b0 });
        if (topR > 1e-4f) out.tris.push_back({ topC, t0, t1 });
    }
}

inline void BuildSpherePrimitive(float radius, float height, GdLocalMesh& out) {
    float rx = std::max(0.001f, radius);
    float ry = std::max(0.001f, height * 0.5f);
    const int rings = 10, segs = 16;
    uint32_t b = static_cast<uint32_t>(out.verts.size());
    for (int r = 0; r <= rings; ++r) {
        float phi = 3.14159265f * static_cast<float>(r) / static_cast<float>(rings);
        float y = std::cos(phi) * ry;
        float sr = std::sin(phi) * rx;
        for (int s = 0; s <= segs; ++s) {
            float th = 6.2831853f * static_cast<float>(s) / static_cast<float>(segs);
            out.verts.push_back({ std::cos(th) * sr, y, std::sin(th) * sr });
        }
    }
    for (int r = 0; r < rings; ++r) {
        for (int s = 0; s < segs; ++s) {
            uint32_t i0 = b + static_cast<uint32_t>(r * (segs + 1) + s);
            uint32_t i1 = i0 + 1;
            uint32_t i2 = i0 + static_cast<uint32_t>(segs + 1);
            uint32_t i3 = i2 + 1;
            if (r > 0) out.tris.push_back({ i0, i2, i1 });
            if (r + 1 < rings) out.tris.push_back({ i1, i2, i3 });
        }
    }
}

inline bool DecodeGodot4SurfaceRawBytes(
    const std::vector<uint8_t>& vData,
    uint32_t vertexCount,
    const std::vector<uint8_t>& iData,
    uint32_t indexCount,
    const float aabb[6],
    bool hasAabb,
    GdLocalMesh& out)
{
    if (vertexCount < 3 || vertexCount > 2000000 || vData.empty()) return false;
    const uint32_t baseV = static_cast<uint32_t>(out.verts.size());

    // Godot 4 uncompressed position stream: 12B float3 (or interleaved >= 12B where vertex_data == vertexCount * 12 or 16)
    if (vData.size() >= static_cast<size_t>(vertexCount) * 12 &&
        (vData.size() % vertexCount == 0) && (vData.size() / vertexCount == 12 || vData.size() / vertexCount >= 16))
    {
        size_t stride = vData.size() / vertexCount;
        // Note: in Godot 4 ArrayMesh non-interleaved attribute streams, positions come FIRST as vertexCount * 12 bytes
        // followed by normals/tangents! Check if float3 at 12B tight packing matches AABB or finite bounds:
        bool useTight12 = (stride != 12);
        if (useTight12 && hasAabb) {
            float f0x = GdF32(vData.data(), false), f0y = GdF32(vData.data() + 4, false), f0z = GdF32(vData.data() + 8, false);
            float f1x = GdF32(vData.data() + 12, false), f1y = GdF32(vData.data() + 16, false), f1z = GdF32(vData.data() + 20, false);
            if (!std::isfinite(f0x) || !std::isfinite(f0y) || !std::isfinite(f0z) ||
                !std::isfinite(f1x) || !std::isfinite(f1y) || !std::isfinite(f1z)) {
                useTight12 = false;
            }
        }
        size_t posStride = useTight12 ? 12u : stride;
        for (uint32_t v = 0; v < vertexCount; ++v) {
            const uint8_t* vp = vData.data() + static_cast<size_t>(v) * posStride;
            float vx = GdF32(vp + 0, false), vy = GdF32(vp + 4, false), vz = GdF32(vp + 8, false);
            if (!std::isfinite(vx) || !std::isfinite(vy) || !std::isfinite(vz)) return false;
            out.verts.push_back({ vx, vy, vz });
        }
    }
    // Godot 4.2+ compressed uint16x4 AABB-normalized position stream (8B per vertex + optional 8B normal/tangent stream)
    else if (vData.size() >= static_cast<size_t>(vertexCount) * 8 && (vData.size() % vertexCount == 0)) {
        float ox = hasAabb ? aabb[0] : -0.5f;
        float oy = hasAabb ? aabb[1] : -0.5f;
        float oz = hasAabb ? aabb[2] : -0.5f;
        float sx = hasAabb ? aabb[3] : 1.0f;
        float sy = hasAabb ? aabb[4] : 1.0f;
        float sz = hasAabb ? aabb[5] : 1.0f;
        for (uint32_t v = 0; v < vertexCount; ++v) {
            const uint8_t* vp = vData.data() + static_cast<size_t>(v) * 8;
            float ux = static_cast<float>(GdU16(vp + 0, false)) / 65535.0f;
            float uy = static_cast<float>(GdU16(vp + 2, false)) / 65535.0f;
            float uz = static_cast<float>(GdU16(vp + 4, false)) / 65535.0f;
            out.verts.push_back({ ox + ux * sx, oy + uy * sy, oz + uz * sz });
        }
    } else {
        return false;
    }

    if (indexCount >= 3 && !iData.empty()) {
        if (vertexCount <= 65535 && iData.size() >= static_cast<size_t>(indexCount) * 2 && iData.size() < static_cast<size_t>(indexCount) * 4) {
            for (uint32_t t = 0; t + 2 < indexCount; t += 3) {
                uint32_t i0 = GdU16(iData.data() + static_cast<size_t>(t + 0) * 2, false);
                uint32_t i1 = GdU16(iData.data() + static_cast<size_t>(t + 1) * 2, false);
                uint32_t i2 = GdU16(iData.data() + static_cast<size_t>(t + 2) * 2, false);
                if (i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount) return false;
                if (i0 != i1 && i1 != i2 && i2 != i0) out.tris.push_back({ baseV + i0, baseV + i1, baseV + i2 });
            }
        } else if (iData.size() >= static_cast<size_t>(indexCount) * 4) {
            for (uint32_t t = 0; t + 2 < indexCount; t += 3) {
                uint32_t i0 = GdU32(iData.data() + static_cast<size_t>(t + 0) * 4, false);
                uint32_t i1 = GdU32(iData.data() + static_cast<size_t>(t + 1) * 4, false);
                uint32_t i2 = GdU32(iData.data() + static_cast<size_t>(t + 2) * 4, false);
                if (i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount) return false;
                if (i0 != i1 && i1 != i2 && i2 != i0) out.tris.push_back({ baseV + i0, baseV + i1, baseV + i2 });
            }
        } else {
            return false;
        }
    } else {
        for (uint32_t t = 0; t + 2 < vertexCount; t += 3) {
            out.tris.push_back({ baseV + t, baseV + t + 1, baseV + t + 2 });
        }
    }

    return !out.tris.empty();
}

inline bool IsLikelyGodotBinaryHeader(const uint8_t* data, size_t size) {
    return data && size >= 12 && (std::memcmp(data, "RSRC", 4) == 0 || std::memcmp(data, "RSCC", 4) == 0);
}

inline bool IsLikelyGodotTextHeader(const uint8_t* data, size_t size) {
    if (!data || size < 12 || IsLikelyGodotBinaryHeader(data, size)) return false;
    size_t scan = std::min<size_t>(size, 256);
    std::string_view sv(reinterpret_cast<const char*>(data), scan);
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n' ||
                           static_cast<uint8_t>(sv.front()) == 0xEF || static_cast<uint8_t>(sv.front()) == 0xBB || static_cast<uint8_t>(sv.front()) == 0xBF)) {
        sv.remove_prefix(1);
    }
    return sv.rfind("[gd_scene", 0) == 0 || sv.rfind("[gd_resource", 0) == 0;
}

} // namespace GodotDetail

inline bool IsLikelyGodotResourceHeader(const uint8_t* data, size_t size) {
    if (!data || size < 12) return false;
    if (std::memcmp(data, "RSRC", 4) == 0 || std::memcmp(data, "RSCC", 4) == 0) return true;
    size_t scan = std::min<size_t>(size, 256);
    std::string_view sv(reinterpret_cast<const char*>(data), scan);
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n' ||
                           static_cast<uint8_t>(sv.front()) == 0xEF || static_cast<uint8_t>(sv.front()) == 0xBB || static_cast<uint8_t>(sv.front()) == 0xBF)) {
        sv.remove_prefix(1);
    }
    return sv.rfind("[gd_scene", 0) == 0 || sv.rfind("[gd_resource", 0) == 0;
}

} // namespace Formats
