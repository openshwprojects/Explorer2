#pragma once
// Cesium3DTilesI3dm.h — OGC / Cesium 3D Tiles Instanced 3D Model (.i3dm — "i3dm") Reader

namespace Formats {

inline bool ParseCesium3DTilesI3dm(const uint8_t* data, size_t size, LoadedMesh3D& outMesh) {
    // 32-byte i3dm v1 header: "i3dm"(4) + ver(4) + byteLen(4) + ftJsonLen(4) + ftBinLen(4) + btJsonLen(4) + btBinLen(4) + gltfFormat(4)
    if (!data || size < 32u || std::memcmp(data, "i3dm", 4) != 0) return false;

    const uint32_t version    = ByteIO::RdU32LE(data + 4u);
    const uint32_t byteLen    = ByteIO::RdU32LE(data + 8u);
    if (version != 1u || byteLen < 32u || byteLen > size) return false;

    const uint32_t ftJsonLen  = ByteIO::RdU32LE(data + 12u);
    const uint32_t ftBinLen   = ByteIO::RdU32LE(data + 16u);
    const uint32_t btJsonLen  = ByteIO::RdU32LE(data + 20u);
    const uint32_t btBinLen   = ByteIO::RdU32LE(data + 24u);
    const uint32_t gltfFormat = ByteIO::RdU32LE(data + 28u);

    const uint64_t bodyOff64 = 32ULL + ftJsonLen + ftBinLen + btJsonLen + btBinLen;
    if (ftJsonLen == 0u || ftJsonLen > 4u * 1024u * 1024u || bodyOff64 > byteLen) return false;

    std::string_view ftJson(reinterpret_cast<const char*>(data + 32u), ftJsonLen);
    while (!ftJson.empty() && (ftJson.back() == ' ' || ftJson.back() == '\0')) ftJson.remove_suffix(1);
    ::Explorer2::Json::Value ftRoot;
    if (!::Explorer2::Json::ParseDocument(ftJson, ftRoot) || !ftRoot.IsObject()) return false;

    const int64_t instCount64 = ftRoot.GetInt64("INSTANCES_LENGTH", 0);
    if (instCount64 <= 0 || instCount64 > 100000) return false;
    const size_t instCount = static_cast<size_t>(instCount64);

    int64_t posByteOff = -1;
    if (const auto* jPos = ftRoot.Find("POSITION")) {
        if (jPos->IsObject()) posByteOff = jPos->GetInt64("byteOffset", -1);
    }
    if (posByteOff < 0 || static_cast<uint64_t>(posByteOff) + instCount * 12ULL > ftBinLen) return false;

    const uint8_t* ftBin = data + 32u + ftJsonLen;
    std::vector<Vec3f> instPositions(instCount);
    for (size_t i = 0; i < instCount; ++i) {
        const uint8_t* p = ftBin + static_cast<size_t>(posByteOff) + i * 12u;
        const float x = ByteIO::RdF32LE(p + 0u);
        const float y = ByteIO::RdF32LE(p + 4u);
        const float z = ByteIO::RdF32LE(p + 8u);
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return false;
        instPositions[i] = { x, y, z };
    }

    LoadedMesh3D protoMesh;
    bool hasProto = false;
    if (gltfFormat == 1u && byteLen - static_cast<size_t>(bodyOff64) >= 20u) {
        const uint8_t* glbPtr = data + static_cast<size_t>(bodyOff64);
        const size_t glbLen   = byteLen - static_cast<size_t>(bodyOff64);
        LoadedMesh3D rawGlb;
        // ParseEmbeddedGlbSlice populates rawGlb.vertices & rawGlb.tris BEFORE FinalizeMeshBoundsAndNormals!
        if (MeshReaders::ParseEmbeddedGlbSlice(glbPtr, glbLen, rawGlb) && !rawGlb.vertices.empty() && !rawGlb.tris.empty()) {
            protoMesh = std::move(rawGlb);
            hasProto = true;
        }
    }

    const size_t maxInstances = std::min<size_t>(instCount, hasProto ? std::max<size_t>(1u, 500000u / std::max<size_t>(1u, protoMesh.tris.size())) : 50000u);
    if (hasProto) {
        outMesh.vertices.reserve(maxInstances * protoMesh.vertices.size());
        outMesh.tris.reserve(maxInstances * protoMesh.tris.size());
        for (size_t i = 0; i < maxInstances; ++i) {
            const uint32_t vBase = static_cast<uint32_t>(outMesh.vertices.size());
            const Vec3f& off = instPositions[i];
            for (const auto& v : protoMesh.vertices) {
                outMesh.vertices.push_back({ v.x + off.x, v.y + off.y, v.z + off.z });
            }
            for (const auto& t : protoMesh.tris) {
                outMesh.tris.push_back({ vBase + t.i0, vBase + t.i1, vBase + t.i2, {} });
            }
        }
    } else if (gltfFormat == 0u) {
        // External glTF URI reference (gltfFormat == 0): emit proxy octahedra at instance positions
        Vec3f lo = instPositions[0], hi = instPositions[0];
        for (size_t i = 0; i < maxInstances; ++i) {
            lo = { std::min(lo.x, instPositions[i].x), std::min(lo.y, instPositions[i].y), std::min(lo.z, instPositions[i].z) };
            hi = { std::max(hi.x, instPositions[i].x), std::max(hi.y, instPositions[i].y), std::max(hi.z, instPositions[i].z) };
        }
        const float span = std::max({ hi.x - lo.x, hi.y - lo.y, hi.z - lo.z, 1.0f });
        const float r = span * 0.03f;
        for (size_t i = 0; i < maxInstances; ++i) {
            MeshBuild3D::EmitOctahedron(outMesh, instPositions[i], r);
        }
    } else {
        return false;
    }

    if (outMesh.vertices.empty() || outMesh.tris.empty()) return false;
    outMesh.formatName = L"Cesium 3D Tiles Instanced Model (.i3dm, " + std::to_wstring(instCount) + L" instances)";
    MeshBuild3D::FinalizeMeshBoundsAndNormals(outMesh);
    return outMesh.loadedOk;
}

} // namespace Formats
