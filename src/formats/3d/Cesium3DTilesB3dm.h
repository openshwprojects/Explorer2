#pragma once
// Cesium3DTilesB3dm.h — OGC / Cesium 3D Tiles Batched 3D Model (.b3dm — "b3dm") Reader

namespace Formats {

inline bool ParseCesium3DTilesB3dm(const uint8_t* data, size_t size, LoadedMesh3D& outMesh) {
    // 28-byte b3dm v1 header (also handle legacy 20/24-byte pre-1.0 b3dm headers)
    if (!data || size < 48u || std::memcmp(data, "b3dm", 4) != 0) return false;

    const uint32_t version   = ByteIO::RdU32LE(data + 4u);
    const uint32_t byteLen   = ByteIO::RdU32LE(data + 8u);
    if (version != 1u || byteLen < 28u || byteLen > size) return false;

    const uint32_t ftJsonLen = ByteIO::RdU32LE(data + 12u);
    const uint32_t ftBinLen  = ByteIO::RdU32LE(data + 16u);
    const uint32_t btJsonLen = ByteIO::RdU32LE(data + 20u);
    const uint32_t btBinLen  = ByteIO::RdU32LE(data + 24u);

    const uint64_t glbOff64 = 28ULL + ftJsonLen + ftBinLen + btJsonLen + btBinLen;
    if (glbOff64 + 20ULL > byteLen) return false;
    const size_t glbOff = static_cast<size_t>(glbOff64);
    const size_t glbLen = static_cast<size_t>(byteLen) - glbOff;

    if (ByteIO::RdU32LE(data + glbOff) != 0x46546C67u) return false; // embedded glTF 2.0 "glTF"

    uint32_t batchLen = 0u;
    if (ftJsonLen > 0u && ftJsonLen <= 1024u * 1024u) {
        std::string_view ftJson(reinterpret_cast<const char*>(data + 28u), ftJsonLen);
        while (!ftJson.empty() && (ftJson.back() == ' ' || ftJson.back() == '\0')) ftJson.remove_suffix(1);
        ::Explorer2::Json::Value root;
        if (::Explorer2::Json::ParseDocument(ftJson, root) && root.IsObject()) {
            batchLen = static_cast<uint32_t>(std::max<int64_t>(0, root.GetInt64("BATCH_LENGTH", 0)));
        }
    }

    if (!MeshReaders::ParseEmbeddedGlbSlice(data + glbOff, glbLen, outMesh)) return false;

    outMesh.formatName = (batchLen > 0u)
        ? (L"Cesium 3D Tiles Batched Model (.b3dm, " + std::to_wstring(batchLen) + L" features)")
        : L"Cesium 3D Tiles Batched Model (.b3dm)";
    MeshBuild3D::FinalizeMeshBoundsAndNormals(outMesh);
    return outMesh.loadedOk;
}

} // namespace Formats
