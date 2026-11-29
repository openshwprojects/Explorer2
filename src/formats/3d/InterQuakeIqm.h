#pragma once
// InterQuakeIqm.h — Inter-Quake Model (.iqm) v1/v2 Mesh & Skeletal Rig Reader
#include "../common/MeshFormatCommon.h"

namespace Formats {

inline bool ParseInterQuakeIqm(const uint8_t* data, size_t size, LoadedMesh3D& mesh) {
    if (!data || size < 124u || std::memcmp(data, "INTERQUAKEMODEL\0", 16) != 0) return false;

    const uint32_t version   = ByteIO::RdU32LE(data + 16);
    if (version != 1u && version != 2u) return false;

    const uint32_t numVar    = ByteIO::RdU32LE(data + 36);
    const uint32_t numVerts  = ByteIO::RdU32LE(data + 40);
    const uint32_t ofsVar    = ByteIO::RdU32LE(data + 44);
    const uint32_t numTris   = ByteIO::RdU32LE(data + 48);
    const uint32_t ofsTris   = ByteIO::RdU32LE(data + 52);
    const uint32_t numJoints = ByteIO::RdU32LE(data + 60);
    const uint32_t ofsJoints = ByteIO::RdU32LE(data + 64);
    const uint32_t numFrames = ByteIO::RdU32LE(data + 76);

    mesh.vertices.clear();
    mesh.tris.clear();
    mesh.formatName = L"Inter-Quake 3D Model (.iqm)";
    if (numFrames > 0u) mesh.animFrameCount = numFrames;

    // Branch A: Geometry mesh (FLOAT, HALF, or DOUBLE position vertex array)
    if (numVerts > 0u && numTris > 0u) {
        if (numVerts > 2000000u || numTris > 4000000u || numVar == 0u || numVar > 256u) return false;
        if (static_cast<uint64_t>(ofsVar) + static_cast<uint64_t>(numVar) * 20ULL > size) return false;
        if (static_cast<uint64_t>(ofsTris) + static_cast<uint64_t>(numTris) * 12ULL > size) return false;

        bool foundPos = false;
        for (uint32_t a = 0; a < numVar; ++a) {
            const uint8_t* va = data + ofsVar + static_cast<size_t>(a) * 20u;
            const uint32_t vaType = ByteIO::RdU32LE(va + 0u);  // 0 = IQM_POSITION
            const uint32_t vaFmt  = ByteIO::RdU32LE(va + 8u);  // 6 = IQM_HALF, 7 = IQM_FLOAT, 8 = IQM_DOUBLE
            const uint32_t vaSize = ByteIO::RdU32LE(va + 12u); // >= 3 components
            const uint32_t vaOfs  = ByteIO::RdU32LE(va + 16u);
            if (vaType != 0u || vaSize < 3u || vaSize > 16u) continue;

            const uint64_t compBytes = (vaFmt == 6u) ? 2ULL : (vaFmt == 7u) ? 4ULL : (vaFmt == 8u) ? 8ULL : 0ULL;
            if (compBytes == 0ULL) continue;
            const uint64_t stride = static_cast<uint64_t>(vaSize) * compBytes;
            if (static_cast<uint64_t>(vaOfs) + static_cast<uint64_t>(numVerts) * stride > size) return false;

            auto rdComp = [&](const uint8_t* cp) -> float {
                if (vaFmt == 6u) return ByteIO::HalfToFloat(ByteIO::RdU16LE(cp));
                if (vaFmt == 8u) return static_cast<float>(ByteIO::RdF64LE(cp));
                return ByteIO::RdF32LE(cp);
            };

            mesh.vertices.reserve(std::min<size_t>(numVerts, 65536u));
            for (uint32_t v = 0; v < numVerts; ++v) {
                const uint8_t* vp = data + vaOfs + static_cast<size_t>(v * stride);
                const float x = rdComp(vp + 0u * compBytes);
                const float y = rdComp(vp + 1u * compBytes);
                const float z = rdComp(vp + 2u * compBytes);
                if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
                    mesh.vertices.clear();
                    return false;
                }
                mesh.vertices.push_back({ x, z, -y }); // Right-handed Z-up -> Studio Y-up
            }
            foundPos = true;
            break;
        }
        if (!foundPos) return false;

        mesh.tris.reserve(std::min<size_t>(numTris, 65536u));
        for (uint32_t t = 0; t < numTris; ++t) {
            const uint8_t* tp = data + ofsTris + static_cast<size_t>(t) * 12u;
            const uint32_t i0 = ByteIO::RdU32LE(tp + 0u);
            const uint32_t i1 = ByteIO::RdU32LE(tp + 4u);
            const uint32_t i2 = ByteIO::RdU32LE(tp + 8u);
            if (i0 < numVerts && i1 < numVerts && i2 < numVerts && i0 != i1 && i1 != i2 && i0 != i2) {
                mesh.tris.push_back({ i0, i2, i1, {} });
            }
        }
        return !mesh.vertices.empty() && !mesh.tris.empty();
    }

    // Branch B: Skeletal animation / rig-only .iqm file (numVerts == 0 && numJoints > 0)
    if (numJoints >= 2u && numJoints <= 4096u) {
        const size_t jointStride = (version == 1u) ? 40u : 48u;
        if (static_cast<uint64_t>(ofsJoints) + static_cast<uint64_t>(numJoints) * jointStride > size) return false;

        struct Q4 { float x = 0, y = 0, z = 0, w = 1; };
        struct JointWorld { Vec3f pos{}; Q4 rot{}; Vec3f scale{ 1, 1, 1 }; int32_t parent = -1; };
        std::vector<JointWorld> jw(numJoints);

        for (uint32_t j = 0; j < numJoints; ++j) {
            const uint8_t* jp = data + ofsJoints + static_cast<size_t>(j) * jointStride;
            const int32_t parent = ByteIO::RdI32LE(jp + 4u);
            const Vec3f tr = { ByteIO::RdFiniteF32LE(jp + 8u), ByteIO::RdFiniteF32LE(jp + 12u), ByteIO::RdFiniteF32LE(jp + 16u) };
            Q4 q{};
            Vec3f sc{ 1.0f, 1.0f, 1.0f };
            if (version == 2u) {
                q = { ByteIO::RdFiniteF32LE(jp + 20u), ByteIO::RdFiniteF32LE(jp + 24u),
                      ByteIO::RdFiniteF32LE(jp + 28u), ByteIO::RdFiniteF32LE(jp + 32u) };
                sc = { ByteIO::RdFiniteF32LE(jp + 36u), ByteIO::RdFiniteF32LE(jp + 40u), ByteIO::RdFiniteF32LE(jp + 44u) };
            } else {
                // IQM v1 stores Euler radians rotate[3] + scale[3]
                const float ex = ByteIO::RdFiniteF32LE(jp + 20u) * 0.5f;
                const float ey = ByteIO::RdFiniteF32LE(jp + 24u) * 0.5f;
                const float ez = ByteIO::RdFiniteF32LE(jp + 28u) * 0.5f;
                const float cx = std::cos(ex), sx = std::sin(ex);
                const float cy = std::cos(ey), sy = std::sin(ey);
                const float cz = std::cos(ez), sz = std::sin(ez);
                q = { sx * cy * cz - cx * sy * sz, cx * sy * cz + sx * cy * sz,
                      cx * cy * sz - sx * sy * cz, cx * cy * cz + sx * sy * sz };
                sc = { ByteIO::RdFiniteF32LE(jp + 32u), ByteIO::RdFiniteF32LE(jp + 36u), ByteIO::RdFiniteF32LE(jp + 40u - 4u) };
            }
            const float qLen = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
            if (qLen > 1e-6f) { q.x /= qLen; q.y /= qLen; q.z /= qLen; q.w /= qLen; } else { q = { 0, 0, 0, 1 }; }

            jw[j].parent = parent;
            if (parent >= 0 && static_cast<uint32_t>(parent) < j) {
                const auto& pj = jw[static_cast<size_t>(parent)];
                const Vec3f scaled = { tr.x * pj.scale.x, tr.y * pj.scale.y, tr.z * pj.scale.z };
                const Vec3f rotTr = MeshBuild3D::QuatRotate(pj.rot, scaled);
                jw[j].pos   = { pj.pos.x + rotTr.x, pj.pos.y + rotTr.y, pj.pos.z + rotTr.z };
                jw[j].rot   = MeshBuild3D::QuatMul(pj.rot, q);
                jw[j].scale = { pj.scale.x * sc.x, pj.scale.y * sc.y, pj.scale.z * sc.z };
                MeshBuild3D::AppendOctahedralBonePrism(
                    mesh,
                    { pj.pos.x, pj.pos.z, -pj.pos.y },
                    { jw[j].pos.x, jw[j].pos.z, -jw[j].pos.y },
                    0.12f, 0.01f);
            } else {
                jw[j].pos = tr;
                jw[j].rot = q;
                jw[j].scale = sc;
            }
        }
        if (!mesh.tris.empty()) {
            mesh.formatName = L"Inter-Quake Skeleton (.iqm)";
            return true;
        }
    }

    return false;
}

} // namespace Formats
