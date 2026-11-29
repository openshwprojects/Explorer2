#pragma once
// Cesium3DTilesPnts.h — OGC / Cesium 3D Tiles Point Cloud (.pnts — "pnts") Reader

namespace Formats {

inline bool ParseCesium3DTilesPnts(const uint8_t* data, size_t size, LoadedMesh3D& outMesh) {
    // 28-byte pnts v1 header: "pnts"(4) + ver(4) + byteLen(4) + ftJsonLen(4) + ftBinLen(4) + btJsonLen(4) + btBinLen(4)
    if (!data || size < 28u || std::memcmp(data, "pnts", 4) != 0) return false;

    const uint32_t version   = ByteIO::RdU32LE(data + 4u);
    const uint32_t byteLen   = ByteIO::RdU32LE(data + 8u);
    if (version != 1u || byteLen < 28u || byteLen > size) return false;

    const uint32_t ftJsonLen = ByteIO::RdU32LE(data + 12u);
    const uint32_t ftBinLen  = ByteIO::RdU32LE(data + 16u);
    const uint32_t btJsonLen = ByteIO::RdU32LE(data + 20u);
    const uint32_t btBinLen  = ByteIO::RdU32LE(data + 24u);

    if (ftJsonLen == 0u || ftJsonLen > 4u * 1024u * 1024u) return false;
    if (28ULL + ftJsonLen + ftBinLen + btJsonLen + btBinLen > byteLen) return false;

    std::string_view ftJson(reinterpret_cast<const char*>(data + 28u), ftJsonLen);
    while (!ftJson.empty() && (ftJson.back() == ' ' || ftJson.back() == '\0')) ftJson.remove_suffix(1);
    ::Explorer2::Json::Value ftRoot;
    if (!::Explorer2::Json::ParseDocument(ftJson, ftRoot) || !ftRoot.IsObject()) return false;

    const int64_t ptsCount64 = ftRoot.GetInt64("POINTS_LENGTH", 0);
    if (ptsCount64 <= 0 || ptsCount64 > 2000000) return false;
    const size_t ptsCount = static_cast<size_t>(ptsCount64);

    const uint8_t* ftBin = data + 28u + ftJsonLen;
    std::vector<Vec3f> pts;
    const size_t stride = std::max<size_t>(1u, ptsCount / 50000u);
    pts.reserve((ptsCount + stride - 1u) / stride);

    if (const auto* jPos = ftRoot.Find("POSITION")) {
        if (!jPos->IsObject()) return false;
        const int64_t off = jPos->GetInt64("byteOffset", -1);
        if (off < 0 || static_cast<uint64_t>(off) + ptsCount * 12ULL > ftBinLen) return false;
        for (size_t i = 0; i < ptsCount; i += stride) {
            const uint8_t* p = ftBin + static_cast<size_t>(off) + i * 12u;
            const float x = ByteIO::RdF32LE(p + 0u);
            const float y = ByteIO::RdF32LE(p + 4u);
            const float z = ByteIO::RdF32LE(p + 8u);
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return false;
            pts.push_back({ x, y, z });
        }
    } else if (const auto* jQPos = ftRoot.Find("POSITION_QUANTIZED")) {
        if (!jQPos->IsObject()) return false;
        const int64_t off = jQPos->GetInt64("byteOffset", -1);
        if (off < 0 || static_cast<uint64_t>(off) + ptsCount * 6ULL > ftBinLen) return false;
        const auto* jVolOff = ftRoot.Find("QUANTIZED_VOLUME_OFFSET");
        const auto* jVolScl = ftRoot.Find("QUANTIZED_VOLUME_SCALE");
        if (!jVolOff || !jVolOff->IsArray() || jVolOff->arrVal.size() < 3u ||
            !jVolScl || !jVolScl->IsArray() || jVolScl->arrVal.size() < 3u)
        {
            return false;
        }
        const float ox = static_cast<float>(jVolOff->arrVal[0].numVal);
        const float oy = static_cast<float>(jVolOff->arrVal[1].numVal);
        const float oz = static_cast<float>(jVolOff->arrVal[2].numVal);
        const float sx = static_cast<float>(jVolScl->arrVal[0].numVal) / 65535.0f;
        const float sy = static_cast<float>(jVolScl->arrVal[1].numVal) / 65535.0f;
        const float sz = static_cast<float>(jVolScl->arrVal[2].numVal) / 65535.0f;
        for (size_t i = 0; i < ptsCount; i += stride) {
            const uint8_t* p = ftBin + static_cast<size_t>(off) + i * 6u;
            pts.push_back({
                ox + ByteIO::RdU16LE(p + 0u) * sx,
                oy + ByteIO::RdU16LE(p + 2u) * sy,
                oz + ByteIO::RdU16LE(p + 4u) * sz
            });
        }
    } else {
        return false;
    }

    if (pts.empty()) return false;

    Vec3f lo = pts[0], hi = pts[0];
    for (const auto& p : pts) {
        lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) };
        hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) };
    }
    const float span = std::max({ hi.x - lo.x, hi.y - lo.y, hi.z - lo.z, 1.0f });
    const float r = std::max(1e-4f, span * 0.012f);
    outMesh.vertices.reserve(pts.size() * 6u);
    outMesh.tris.reserve(pts.size() * 8u);
    for (const auto& p : pts) {
        MeshBuild3D::EmitOctahedron(outMesh, p, r);
    }

    outMesh.formatName = L"Cesium 3D Tiles Point Cloud (.pnts, " + std::to_wstring(ptsCount) + L" pts)";
    MeshBuild3D::FinalizeMeshBoundsAndNormals(outMesh);
    return outMesh.loadedOk;
}

} // namespace Formats
