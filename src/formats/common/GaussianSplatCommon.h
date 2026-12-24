#pragma once
// GaussianSplatCommon.h — Gaussian splats drawn as ellipsoids, and the reads shared with OpenVDB
// Part of MeshFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace SplatVdbDetail {

// little-endian loads (ByteIO.h)
inline uint16_t RdU16(const uint8_t* p) { return ::Explorer2::ByteIO::RdU16LE(p); }
inline uint32_t RdU32(const uint8_t* p) { return ::Explorer2::ByteIO::RdU32LE(p); }
inline int32_t RdI32(const uint8_t* p) { return ::Explorer2::ByteIO::RdI32LE(p); }
inline uint64_t RdU64(const uint8_t* p) { return ::Explorer2::ByteIO::RdU64LE(p); }
inline int64_t RdI64(const uint8_t* p) { return ::Explorer2::ByteIO::RdI64LE(p); }
inline float RdF32(const uint8_t* p) { return ::Explorer2::ByteIO::RdF32LE(p); }
inline double RdF64(const uint8_t* p) { return ::Explorer2::ByteIO::RdF64LE(p); }

inline float HalfToF32Splat(uint16_t h) { return ::Explorer2::ByteIO::HalfToFloat(h); }

struct GaussianPrim {
    Vec3f pos = { 0, 0, 0 };
    Vec3f scale = { 0.05f, 0.05f, 0.05f };
    float qw = 1.0f, qx = 0.0f, qy = 0.0f, qz = 0.0f;
    uint8_t alpha = 255;
};

// Emits oriented 3D anisotropic Gaussian octahedra (6 verts, 8 tris per Gaussian)
inline void EmitGaussianEllipsoids(const std::vector<GaussianPrim>& splats, LoadedMesh3D& mesh) {
    if (splats.empty()) return;
    constexpr size_t kMaxEllipsoids = 35000;
    size_t step = std::max<size_t>(1, splats.size() / kMaxEllipsoids);

    static const Vec3f kOct[6] = {
        { 1.0f, 0.0f, 0.0f }, {-1.0f, 0.0f, 0.0f },
        { 0.0f, 1.0f, 0.0f }, { 0.0f,-1.0f, 0.0f },
        { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f,-1.0f }
    };
    static const uint32_t kOctTris[8][3] = {
        {0,2,4}, {4,2,1}, {1,2,5}, {5,2,0},
        {4,3,0}, {1,3,4}, {5,3,1}, {0,3,5}
    };

    mesh.vertices.reserve(std::min(splats.size() / step, kMaxEllipsoids) * 6);
    mesh.tris.reserve(std::min(splats.size() / step, kMaxEllipsoids) * 8);

    for (size_t i = 0; i < splats.size() && mesh.tris.size() < kMaxEllipsoids * 8; i += step) {
        const GaussianPrim& g = splats[i];
        if (g.alpha <= 2) continue;

        float w = g.qw, x = g.qx, y = g.qy, z = g.qz;
        float n = std::sqrt(w * w + x * x + y * y + z * z);
        if (n > 1e-6f) { w /= n; x /= n; y /= n; z /= n; }
        else { w = 1.0f; x = y = z = 0.0f; }

        // 3x3 rotation matrix columns multiplied by anisotropic Gaussian sigma scales (2.0 sigma visual hull)
        float sx = std::clamp(g.scale.x * 2.0f, 1e-4f, 1e5f);
        float sy = std::clamp(g.scale.y * 2.0f, 1e-4f, 1e5f);
        float sz = std::clamp(g.scale.z * 2.0f, 1e-4f, 1e5f);

        Vec3f ax = { (1.0f - 2.0f * (y * y + z * z)) * sx, (2.0f * (x * y + w * z)) * sx, (2.0f * (x * z - w * y)) * sx };
        Vec3f ay = { (2.0f * (x * y - w * z)) * sy, (1.0f - 2.0f * (x * x + z * z)) * sy, (2.0f * (y * z + w * x)) * sy };
        Vec3f az = { (2.0f * (x * z + w * y)) * sz, (2.0f * (y * z - w * x)) * sz, (1.0f - 2.0f * (x * x + y * y)) * sz };

        uint32_t vb = static_cast<uint32_t>(mesh.vertices.size());
        for (int k = 0; k < 6; ++k) {
            const Vec3f& u = kOct[k];
            mesh.vertices.push_back({
                g.pos.x + ax.x * u.x + ay.x * u.y + az.x * u.z,
                g.pos.y + ax.y * u.x + ay.y * u.y + az.y * u.z,
                g.pos.z + ax.z * u.x + ay.z * u.y + az.z * u.z
            });
        }
        for (int t = 0; t < 8; ++t) {
            mesh.tris.push_back({ vb + kOctTris[t][0], vb + kOctTris[t][1], vb + kOctTris[t][2], {} });
        }
    }
}

} // namespace SplatVdbDetail

} // namespace Formats
