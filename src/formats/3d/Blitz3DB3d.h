#pragma once
// Blitz3DB3d.h — Blitz3D (.b3d — "BB3D") Hierarchical Chunked 3D Mesh Reader
#include "../common/MeshFormatCommon.h"

namespace Formats {

inline bool ParseBlitz3DB3d(const uint8_t* data, size_t size, const std::wstring& ext, LoadedMesh3D& mesh) {
    if (!data || size < 12u) return false;
    if (ext != L".b3d" && std::memcmp(data, "BB3D", 4) != 0) return false;
    if (std::memcmp(data, "BB3D", 4) != 0) return false;

    mesh.vertices.clear();
    mesh.tris.clear();
    mesh.formatName = L"Blitz3D Mesh (.b3d)";

    uint32_t curVBase = 0;

    auto buildNodeMatrix = [](const uint8_t* trsPtr, float outMat[16]) {
        const float px = ByteIO::RdFiniteF32LE(trsPtr + 0u);
        const float py = ByteIO::RdFiniteF32LE(trsPtr + 4u);
        const float pz = ByteIO::RdFiniteF32LE(trsPtr + 8u);
        float sx = ByteIO::RdFiniteF32LE(trsPtr + 12u);
        float sy = ByteIO::RdFiniteF32LE(trsPtr + 16u);
        float sz = ByteIO::RdFiniteF32LE(trsPtr + 20u);
        if (std::fabs(sx) < 1e-6f) sx = 1.0f;
        if (std::fabs(sy) < 1e-6f) sy = 1.0f;
        if (std::fabs(sz) < 1e-6f) sz = 1.0f;
        // Blitz3D NODE quaternion order: w, x, y, z
        float qw = ByteIO::RdFiniteF32LE(trsPtr + 24u);
        float qx = ByteIO::RdFiniteF32LE(trsPtr + 28u);
        float qy = ByteIO::RdFiniteF32LE(trsPtr + 32u);
        float qz = ByteIO::RdFiniteF32LE(trsPtr + 36u);
        const float qLen = std::sqrt(qw * qw + qx * qx + qy * qy + qz * qz);
        if (qLen > 1e-6f) { qw /= qLen; qx /= qLen; qy /= qLen; qz /= qLen; }
        else { qw = 1.0f; qx = qy = qz = 0.0f; }

        const float xx = qx * qx, yy = qy * qy, zz = qz * qz;
        const float xy = qx * qy, xz = qx * qz, yz = qy * qz;
        const float wx = qw * qx, wy = qw * qy, wz = qw * qz;

        outMat[0]  = (1.0f - 2.0f * (yy + zz)) * sx;
        outMat[1]  = (2.0f * (xy - wz)) * sy;
        outMat[2]  = (2.0f * (xz + wy)) * sz;
        outMat[3]  = px;
        outMat[4]  = (2.0f * (xy + wz)) * sx;
        outMat[5]  = (1.0f - 2.0f * (xx + zz)) * sy;
        outMat[6]  = (2.0f * (yz - wx)) * sz;
        outMat[7]  = py;
        outMat[8]  = (2.0f * (xz - wy)) * sx;
        outMat[9]  = (2.0f * (yz + wx)) * sy;
        outMat[10] = (1.0f - 2.0f * (xx + yy)) * sz;
        outMat[11] = pz;
        outMat[12] = 0.0f; outMat[13] = 0.0f; outMat[14] = 0.0f; outMat[15] = 1.0f;
    };

    auto walkChunks = [&](auto& self, size_t start, size_t end, const float curMat[16], int depth) -> void {
        if (depth > 32) return;
        size_t p = start;
        while (end - p >= 8u) {
            char tag[5] = {};
            std::memcpy(tag, data + p, 4);
            const uint32_t cLen = ByteIO::RdU32LE(data + p + 4u);
            p += 8u;
            if (cLen > end - p) break; // 32-bit overflow-safe
            const size_t cEnd = p + static_cast<size_t>(cLen);

            if (std::memcmp(tag, "MESH", 4) == 0 && cLen >= 4u) {
                curVBase = static_cast<uint32_t>(mesh.vertices.size());
                self(self, p + 4u, cEnd, curMat, depth + 1);
            } else if (std::memcmp(tag, "NODE", 4) == 0) {
                size_t np = p;
                while (np < cEnd && data[np] != 0u) ++np;
                if (np < cEnd && cEnd - (np + 1u) >= 40u) {
                    float localMat[16] = {};
                    float childWorld[16] = {};
                    buildNodeMatrix(data + np + 1u, localMat);
                    MeshBuild3D::MatMul4RowMajor(curMat, localMat, childWorld);
                    self(self, np + 41u, cEnd, childWorld, depth + 1);
                }
            } else if (std::memcmp(tag, "ANIM", 4) == 0 && cLen >= 12u) {
                const int32_t frames = ByteIO::RdI32LE(data + p + 4u);
                if (frames > 0 && frames <= 1000000) {
                    mesh.animFrameCount = std::max<size_t>(mesh.animFrameCount, static_cast<size_t>(frames));
                }
            } else if (std::memcmp(tag, "VRTS", 4) == 0 && cLen >= 12u) {
                curVBase = static_cast<uint32_t>(mesh.vertices.size());
                const uint32_t vFlags = ByteIO::RdU32LE(data + p + 0u);
                const uint32_t tcSets = ByteIO::RdU32LE(data + p + 4u);
                const uint32_t tcSize = ByteIO::RdU32LE(data + p + 8u);
                const uint64_t stride64 = 12ULL + ((vFlags & 1u) ? 12ULL : 0ULL) + ((vFlags & 2u) ? 16ULL : 0ULL) +
                                          static_cast<uint64_t>(tcSets) * static_cast<uint64_t>(tcSize) * 4ULL;
                if (stride64 >= 12ULL && stride64 <= 256ULL) {
                    const size_t stride = static_cast<size_t>(stride64);
                    for (size_t vp = p + 12u; cEnd - vp >= stride && mesh.vertices.size() < 2000000u; vp += stride) {
                        const float lx = ByteIO::RdF32LE(data + vp + 0u);
                        const float ly = ByteIO::RdF32LE(data + vp + 4u);
                        const float lz = ByteIO::RdF32LE(data + vp + 8u);
                        if (!std::isfinite(lx) || !std::isfinite(ly) || !std::isfinite(lz)) continue;
                        mesh.vertices.push_back({
                            curMat[0] * lx + curMat[1] * ly + curMat[2]  * lz + curMat[3],
                            curMat[4] * lx + curMat[5] * ly + curMat[6]  * lz + curMat[7],
                            curMat[8] * lx + curMat[9] * ly + curMat[10] * lz + curMat[11]
                        });
                    }
                }
            } else if (std::memcmp(tag, "TRIS", 4) == 0 && cLen >= 16u) {
                for (size_t tp = p + 4u; cEnd - tp >= 12u && mesh.tris.size() < 4000000u; tp += 12u) {
                    const uint32_t r0 = ByteIO::RdU32LE(data + tp + 0u);
                    const uint32_t r1 = ByteIO::RdU32LE(data + tp + 4u);
                    const uint32_t r2 = ByteIO::RdU32LE(data + tp + 8u);
                    if (r0 > mesh.vertices.size() || r1 > mesh.vertices.size() || r2 > mesh.vertices.size()) continue;
                    const uint32_t i0 = curVBase + r0;
                    const uint32_t i1 = curVBase + r1;
                    const uint32_t i2 = curVBase + r2;
                    if (i0 < mesh.vertices.size() && i1 < mesh.vertices.size() && i2 < mesh.vertices.size() &&
                        i0 != i1 && i1 != i2 && i0 != i2)
                    {
                        mesh.tris.push_back({ i0, i1, i2, {} });
                    }
                }
            }
            p = cEnd;
        }
    };

    const float kIdentity[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    };
    walkChunks(walkChunks, 12u, size, kIdentity, 0);
    return !mesh.vertices.empty() && !mesh.tris.empty();
}

} // namespace Formats
