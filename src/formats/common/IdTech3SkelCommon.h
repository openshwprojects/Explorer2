#pragma once
// IdTech3SkelCommon.h — Wolfenstein: Enemy Territory skeletal models (MDM / MDX): bones and skinning
// Part of MeshFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace Id3SkelDetail {

inline int32_t R3I32(const uint8_t* p) { int32_t v = 0; std::memcpy(&v, p, 4); return v; }
inline uint16_t R3U16(const uint8_t* p) { uint16_t v = 0; std::memcpy(&v, p, 2); return v; }
inline int16_t R3I16(const uint8_t* p) { int16_t v = 0; std::memcpy(&v, p, 2); return v; }
inline float R3F32(const uint8_t* p) { float v = 0.0f; std::memcpy(&v, p, 4); return v; }

inline Vec3f Id3ZUpToViewport(float x, float y, float z) {
    return { x, z, -y };
}

struct Id3Bone3x4 {
    float m[3][4] = {
        { 1.0f, 0.0f, 0.0f, 0.0f },
        { 0.0f, 1.0f, 0.0f, 0.0f },
        { 0.0f, 0.0f, 1.0f, 0.0f }
    };

    void Transform(float ox, float oy, float oz, float& wx, float& wy, float& wz) const {
        wx = m[0][0] * ox + m[0][1] * oy + m[0][2] * oz + m[0][3];
        wy = m[1][0] * ox + m[1][1] * oy + m[1][2] * oz + m[1][3];
        wz = m[2][0] * ox + m[2][1] * oy + m[2][2] * oz + m[2][3];
    }
};

// Reconstruct world-space 3x4 bone matrices from RTCW .mds / WolfET .mdx compressed bone frames
inline bool DecodeWolfCompressedBones(
    const uint8_t* boneInfoPtr,
    size_t boneInfoStride, // 84 for MDS, 80 for MDX
    const uint8_t* framePtr,
    size_t frameAvailableBytes,
    int32_t numBones,
    std::vector<Id3Bone3x4>& outBones,
    std::vector<int32_t>& outParents)
{
    if (numBones <= 0 || numBones > 1024) return false;
    if (frameAvailableBytes < 52ULL + static_cast<size_t>(numBones) * 24ULL) return false;

    outBones.assign(static_cast<size_t>(numBones), Id3Bone3x4{});
    outParents.assign(static_cast<size_t>(numBones), -1);

    // Frame header: bounds[2](24) + localOrigin(12) + radius(4) + parentOffset(12) = 52 bytes
    const float rootOx = R3F32(framePtr + 40);
    const float rootOy = R3F32(framePtr + 44);
    const float rootOz = R3F32(framePtr + 48);

    constexpr float kShortToRad = 6.28318530718f / 65536.0f;

    for (int32_t b = 0; b < numBones; ++b) {
        const uint8_t* bi = boneInfoPtr + static_cast<size_t>(b) * boneInfoStride;
        int32_t parent = R3I32(bi + 64);
        float parentDist = R3F32(bi + 72);
        if (!std::isfinite(parentDist)) parentDist = 0.0f;
        outParents[static_cast<size_t>(b)] = parent;

        const uint8_t* cb = framePtr + 52 + static_cast<size_t>(b) * 24;
        const float pitch = static_cast<float>(R3I16(cb + 0)) * kShortToRad;
        const float yaw   = static_cast<float>(R3I16(cb + 2)) * kShortToRad;
        const float roll  = static_cast<float>(R3I16(cb + 4)) * kShortToRad;
        const float oPitch = static_cast<float>(R3I16(cb + 8)) * kShortToRad;
        const float oYaw   = static_cast<float>(R3I16(cb + 10)) * kShortToRad;

        float cp = std::cos(pitch), sp = std::sin(pitch);
        float cy = std::cos(yaw),   sy = std::sin(yaw);
        float cr = std::cos(roll),  sr = std::sin(roll);

        Id3Bone3x4& bm = outBones[static_cast<size_t>(b)];
        // Quake / RTCW AnglesToAxis(pitch, yaw, roll): forward, right->left, up
        bm.m[0][0] = cp * cy;
        bm.m[1][0] = cp * sy;
        bm.m[2][0] = -sp;

        bm.m[0][1] = -( -1.0f * sr * sp * cy + -1.0f * cr * -sy );
        bm.m[1][1] = -( -1.0f * sr * sp * sy + -1.0f * cr * cy );
        bm.m[2][1] = -( -1.0f * sr * cp );

        bm.m[0][2] = ( cr * sp * cy + -sr * -sy );
        bm.m[1][2] = ( cr * sp * sy + -sr * cy );
        bm.m[2][2] = cr * cp;

        if (parent >= 0 && parent < b) {
            float cop = std::cos(oPitch), sop = std::sin(oPitch);
            float coy = std::cos(oYaw),   soy = std::sin(oYaw);
            bm.m[0][3] = outBones[static_cast<size_t>(parent)].m[0][3] + cop * coy * parentDist;
            bm.m[1][3] = outBones[static_cast<size_t>(parent)].m[1][3] + cop * soy * parentDist;
            bm.m[2][3] = outBones[static_cast<size_t>(parent)].m[2][3] - sop * parentDist;
        } else {
            bm.m[0][3] = rootOx;
            bm.m[1][3] = rootOy;
            bm.m[2][3] = rootOz;
        }
    }
    return true;
}

inline void AppendOctahedralBonePrism(const Vec3f& p0, const Vec3f& p1, LoadedMesh3D& mesh) {
    MeshBuild3D::AppendOctahedralBonePrism(mesh, p0, p1, 0.12f, 1e-4f);
}

inline bool ParseWolfMdxBonesOnly(
    const uint8_t* data,
    size_t size,
    std::vector<Id3Bone3x4>& outBones,
    std::vector<int32_t>& outParents,
    size_t& outFrames)
{
    if (!data || size < 96 || std::memcmp(data, "MDXW", 4) != 0) return false;
    int32_t ver = R3I32(data + 4);
    if (ver != 2) return false;
    int32_t numFrames = R3I32(data + 72);
    int32_t numBones  = R3I32(data + 76);
    int32_t ofsFrames = R3I32(data + 80);
    int32_t ofsBones  = R3I32(data + 84);
    if (numFrames <= 0 || numBones <= 0 || numBones > 1024 || ofsFrames < 88 || ofsBones < 88) return false;
    if (static_cast<uint64_t>(ofsBones) + static_cast<uint64_t>(numBones) * 80ULL > size) return false;
    if (static_cast<uint64_t>(ofsFrames) + 52ULL + static_cast<uint64_t>(numBones) * 24ULL > size) return false;
    outFrames = static_cast<size_t>(numFrames);
    return DecodeWolfCompressedBones(
        data + ofsBones, 80,
        data + ofsFrames, size - static_cast<size_t>(ofsFrames),
        numBones, outBones, outParents);
}

inline bool ParseWolfMdmWithBones(
    const uint8_t* data,
    size_t size,
    const std::vector<Id3Bone3x4>* optBones,
    LoadedMesh3D& mesh)
{
    if (!data || size < 100 || std::memcmp(data, "MDMW", 4) != 0) return false;
    if (R3I32(data + 4) != 3) return false;
    int32_t numSurfaces = R3I32(data + 80);
    int32_t ofsSurfaces = R3I32(data + 84);
    if (numSurfaces <= 0 || numSurfaces > 1024 || ofsSurfaces < 96 || static_cast<size_t>(ofsSurfaces) >= size) {
        return false;
    }

    size_t sPos = static_cast<size_t>(ofsSurfaces);
    for (int32_t s = 0; s < numSurfaces; ++s) {
        if (sPos + 176 > size) return false;
        int32_t numVerts = R3I32(data + sPos + 144);
        int32_t ofsVerts = R3I32(data + sPos + 148);
        int32_t numTris  = R3I32(data + sPos + 152);
        int32_t ofsTris  = R3I32(data + sPos + 156);
        int32_t ofsEnd   = R3I32(data + sPos + 172);
        if (ofsEnd <= 0 || sPos + static_cast<size_t>(ofsEnd) > size) return false;
        const size_t sEnd = sPos + static_cast<size_t>(ofsEnd);
        if (numVerts <= 0 || numVerts > 500000 || numTris <= 0 || numTris > 1000000 || ofsVerts < 176 || ofsTris < 176) {
            return false;
        }
        if (sPos + static_cast<uint64_t>(ofsTris) + static_cast<uint64_t>(numTris) * 12ULL > sEnd) return false;

        uint32_t baseV = static_cast<uint32_t>(mesh.vertices.size());
        size_t vPos = sPos + static_cast<size_t>(ofsVerts);
        for (int32_t v = 0; v < numVerts; ++v) {
            if (vPos + 24 > sEnd) return false;
            int32_t nWeights = R3I32(data + vPos + 20);
            vPos += 24;
            if (nWeights <= 0 || nWeights > 32 || vPos + static_cast<size_t>(nWeights) * 20 > sEnd) return false;

            float sx = 0.0f, sy = 0.0f, sz = 0.0f, wSum = 0.0f;
            for (int32_t w = 0; w < nWeights; ++w) {
                int32_t boneIdx = R3I32(data + vPos + 0);
                float bw        = R3F32(data + vPos + 4);
                float ox        = R3F32(data + vPos + 8);
                float oy        = R3F32(data + vPos + 12);
                float oz        = R3F32(data + vPos + 16);
                vPos += 20;
                if (!std::isfinite(bw) || !std::isfinite(ox) || !std::isfinite(oy) || !std::isfinite(oz)) return false;

                float wx = ox, wy = oy, wz = oz;
                if (optBones && boneIdx >= 0 && static_cast<size_t>(boneIdx) < optBones->size()) {
                    (*optBones)[static_cast<size_t>(boneIdx)].Transform(ox, oy, oz, wx, wy, wz);
                }
                sx += wx * bw;
                sy += wy * bw;
                sz += wz * bw;
                wSum += bw;
            }
            if (wSum > 1e-6f && std::fabs(wSum - 1.0f) > 1e-3f) {
                sx /= wSum; sy /= wSum; sz /= wSum;
            }
            mesh.vertices.push_back(Id3ZUpToViewport(sx, sy, sz));
        }

        const size_t tBase = sPos + static_cast<size_t>(ofsTris);
        for (int32_t t = 0; t < numTris; ++t) {
            int32_t i0 = R3I32(data + tBase + static_cast<size_t>(t) * 12 + 0);
            int32_t i1 = R3I32(data + tBase + static_cast<size_t>(t) * 12 + 4);
            int32_t i2 = R3I32(data + tBase + static_cast<size_t>(t) * 12 + 8);
            if (i0 < 0 || i0 >= numVerts || i1 < 0 || i1 >= numVerts || i2 < 0 || i2 >= numVerts) return false;
            if (i0 == i1 || i1 == i2 || i2 == i0) continue;
            mesh.tris.push_back({
                baseV + static_cast<uint32_t>(i0),
                baseV + static_cast<uint32_t>(i2),
                baseV + static_cast<uint32_t>(i1),
                {}
            });
        }
        sPos = sEnd;
    }
    return !mesh.vertices.empty() && !mesh.tris.empty();
}

} // namespace Id3SkelDetail

} // namespace Formats
