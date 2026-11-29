#pragma once
// QuakeAliasMdl.h — Quake 1 ("IDPO" v6) & Raven Hexen II ("RAPO" v50) Alias 3D Model (.mdl) Reader
#include "../common/MeshFormatCommon.h"

namespace Formats {

inline bool ParseQuakeAliasMdl(const uint8_t* data, size_t size, LoadedMesh3D& mesh) {
    if (!data || size < 84u) return false;

    const bool isQuake1 = (std::memcmp(data, "IDPO", 4) == 0 && ByteIO::RdU32LE(data + 4) == 6u);
    const bool isHexen2 = (size >= 88u && std::memcmp(data, "RAPO", 4) == 0 && ByteIO::RdU32LE(data + 4) == 50u);
    if (!isQuake1 && !isHexen2) return false;

    const float sx = ByteIO::RdF32LE(data + 8),  sy = ByteIO::RdF32LE(data + 12), sz = ByteIO::RdF32LE(data + 16);
    const float tx = ByteIO::RdF32LE(data + 20), ty = ByteIO::RdF32LE(data + 24), tz = ByteIO::RdF32LE(data + 28);
    if (!std::isfinite(sx) || !std::isfinite(sy) || !std::isfinite(sz) ||
        !std::isfinite(tx) || !std::isfinite(ty) || !std::isfinite(tz))
    {
        return false;
    }

    const uint32_t numSkins = ByteIO::RdU32LE(data + 48);
    const uint32_t skinW    = ByteIO::RdU32LE(data + 52);
    const uint32_t skinH    = ByteIO::RdU32LE(data + 56);

    uint32_t numStVerts = 0, numVerts = 0, numTris = 0, numFrames = 0;
    size_t pos = 84u;
    if (isHexen2) {
        numVerts   = ByteIO::RdU32LE(data + 60);
        numTris    = ByteIO::RdU32LE(data + 64);
        numFrames  = ByteIO::RdU32LE(data + 68);
        numStVerts = ByteIO::RdU32LE(data + 84);
        pos = 88u;
    } else {
        numVerts   = ByteIO::RdU32LE(data + 60);
        numTris    = ByteIO::RdU32LE(data + 64);
        numFrames  = ByteIO::RdU32LE(data + 68);
        numStVerts = numVerts;
        pos = 84u;
    }

    if (numVerts == 0u || numTris == 0u || numVerts > 65536u || numTris > 131072u ||
        numSkins > 1024u || skinW > 8192u || skinH > 8192u || numStVerts > 131072u)
    {
        return false;
    }

    const uint64_t skinPixels = static_cast<uint64_t>(skinW) * skinH;
    for (uint32_t s = 0; s < numSkins; ++s) {
        if (size - pos < 4u) return false;
        const uint32_t group = ByteIO::RdU32LE(data + pos);
        pos += 4u;
        if (group == 0u) {
            if (skinPixels > size - pos) return false;
            pos += static_cast<size_t>(skinPixels);
        } else {
            if (size - pos < 4u) return false;
            const uint32_t nb = ByteIO::RdU32LE(data + pos);
            pos += 4u;
            if (nb > 4096u) return false;
            const uint64_t grpBytes = static_cast<uint64_t>(nb) * (4ULL + skinPixels);
            if (grpBytes > size - pos) return false;
            pos += static_cast<size_t>(grpBytes);
        }
    }

    // stvert_t[numStVerts] (12 bytes each)
    const uint64_t stBytes = static_cast<uint64_t>(numStVerts) * 12ULL;
    if (stBytes > size - pos) return false;
    pos += static_cast<size_t>(stBytes);

    // dtriangle_t: 16 bytes in Quake 1 IDPO, 20 bytes in Hexen II RAPO
    const size_t triStride = isHexen2 ? 20u : 16u;
    const uint64_t triBytes = static_cast<uint64_t>(numTris) * triStride;
    if (triBytes > size - pos) return false;

    mesh.vertices.clear();
    mesh.tris.clear();
    mesh.formatName = isHexen2 ? L"Hexen II Alias Model (.mdl RAPO)" : L"Quake Alias 3D Model (.mdl)";
    mesh.animFrameCount = std::max<size_t>(1u, numFrames);

    mesh.tris.reserve(numTris);
    for (uint32_t t = 0; t < numTris; ++t) {
        const uint8_t* tp = data + pos + static_cast<size_t>(t) * triStride;
        uint32_t i0 = 0, i1 = 0, i2 = 0;
        if (isHexen2) {
            i0 = ByteIO::RdU16LE(tp + 4u);
            i1 = ByteIO::RdU16LE(tp + 6u);
            i2 = ByteIO::RdU16LE(tp + 8u);
        } else {
            i0 = ByteIO::RdU32LE(tp + 4u);
            i1 = ByteIO::RdU32LE(tp + 8u);
            i2 = ByteIO::RdU32LE(tp + 12u);
        }
        if (i0 < numVerts && i1 < numVerts && i2 < numVerts && i0 != i1 && i1 != i2 && i0 != i2) {
            mesh.tris.push_back({ i0, i2, i1, {} });
        }
    }
    pos += static_cast<size_t>(triBytes);

    if (size - pos < 4u) { mesh.tris.clear(); return false; }
    const uint32_t frameType = ByteIO::RdU32LE(data + pos);
    pos += 4u;
    if (frameType != 0u) {
        if (size - pos < 12u) { mesh.tris.clear(); return false; }
        const uint32_t nb = ByteIO::RdU32LE(data + pos);
        if (nb == 0u || nb > 65536u) { mesh.tris.clear(); return false; }
        const uint64_t intervalsSkip = 12ULL + 4ULL * static_cast<uint64_t>(nb);
        if (intervalsSkip > size - pos) { mesh.tris.clear(); return false; }
        pos += static_cast<size_t>(intervalsSkip);
    }

    // Simple frame header: bboxmin(4) + bboxmax(4) + name(16) = 24 bytes
    const uint64_t frame0Need = 24ULL + static_cast<uint64_t>(numVerts) * 4ULL;
    if (frame0Need > size - pos) { mesh.tris.clear(); return false; }
    pos += 24u;

    mesh.vertices.reserve(numVerts);
    for (uint32_t v = 0; v < numVerts; ++v) {
        const uint8_t* vp = data + pos + static_cast<size_t>(v) * 4u;
        mesh.vertices.push_back({
            vp[0] * sx + tx,
            vp[2] * sz + tz,
            -(vp[1] * sy + ty)
        });
    }
    return !mesh.vertices.empty() && !mesh.tris.empty();
}

} // namespace Formats
