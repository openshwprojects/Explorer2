#pragma once
#include "../common/MeshBuild3D.h"
// Md2.h — Quake II MD2 (.md2, or any file starting with "IDP2") reader for the 3D viewer.

namespace Formats {

inline bool ParseMd2File(const std::wstring& ext, const std::vector<uint8_t>& buf, uint64_t fileSize, LoadedMesh3D& mesh,
                 uint64_t generation, const std::atomic<uint64_t>* activeGen) {
    using MeshBuild3D::FinalizeMeshBoundsAndNormals;
    (void)fileSize; (void)generation; (void)activeGen;
    if (ext != L".md2" && (buf.size() < 68 || std::memcmp(buf.data(), "IDP2", 4) != 0)) return false;
    if (buf.size() < 68 || std::memcmp(buf.data(), "IDP2", 4) != 0) return false;

    const int32_t version    = ByteIO::RdI32LE(buf.data() + 4);
    const int32_t numXyz     = ByteIO::RdI32LE(buf.data() + 24);
    const int32_t numTris    = ByteIO::RdI32LE(buf.data() + 32);
    const int32_t numFrames  = ByteIO::RdI32LE(buf.data() + 40);
    const int32_t ofsTris    = ByteIO::RdI32LE(buf.data() + 52);
    const int32_t ofsFrames  = ByteIO::RdI32LE(buf.data() + 56);

    const bool sane = (version == 8 && numXyz > 0 && numXyz <= 65536 &&
                       numTris > 0 && numTris <= 131072 &&
                       ofsFrames >= 68 && ofsTris >= 68);
    if (!sane) return false;

    const uint64_t firstFrameEnd = static_cast<uint64_t>(ofsFrames) + 40ULL + static_cast<uint64_t>(numXyz) * 4ULL;
    const uint64_t trianglesEnd  = static_cast<uint64_t>(ofsTris) + static_cast<uint64_t>(numTris) * 12ULL;
    if (firstFrameEnd > buf.size() || trianglesEnd > buf.size()) return false;

    const uint8_t* framePtr = buf.data() + static_cast<size_t>(ofsFrames);
    float scale[3] = {}, translate[3] = {};
    for (int k = 0; k < 3; ++k) {
        scale[k]     = ByteIO::RdF32LE(framePtr + k * 4);
        translate[k] = ByteIO::RdF32LE(framePtr + 12 + k * 4);
        if (!std::isfinite(scale[k]) || !std::isfinite(translate[k])) return false;
    }

    std::string poseName;
    for (size_t i = 0; i < 16u; ++i) {
        const uint8_t c = framePtr[24u + i];
        if (c == 0u) break;
        if (c >= 0x20u && c <= 0x7Eu) poseName.push_back(static_cast<char>(c));
    }

    mesh.vertices.clear();
    mesh.tris.clear();
    mesh.formatName = poseName.empty()
        ? L"Quake II Model (.md2)"
        : (L"Quake II Model (.md2 \u2014 " + PathUtils::Utf8ToWide(poseName) + L")");
    mesh.animFrameCount = static_cast<size_t>(std::max<int32_t>(1, numFrames));

    const uint8_t* vertsPtr = framePtr + 40u;
    mesh.vertices.reserve(static_cast<size_t>(numXyz));
    for (int32_t i = 0; i < numXyz; ++i) {
        const uint8_t* vp = vertsPtr + static_cast<size_t>(i) * 4u;
        const float vx = vp[0] * scale[0] + translate[0];
        const float vy = vp[1] * scale[1] + translate[1];
        const float vz = vp[2] * scale[2] + translate[2];
        mesh.vertices.push_back({ vx, vz, -vy });
    }

    const uint8_t* trisPtr = buf.data() + static_cast<size_t>(ofsTris);
    mesh.tris.reserve(static_cast<size_t>(numTris));
    for (int32_t t = 0; t < numTris; ++t) {
        const uint8_t* tp = trisPtr + static_cast<size_t>(t) * 12u;
        const uint16_t i0 = ByteIO::RdU16LE(tp + 0u);
        const uint16_t i1 = ByteIO::RdU16LE(tp + 2u);
        const uint16_t i2 = ByteIO::RdU16LE(tp + 4u);
        if (i0 < mesh.vertices.size() && i1 < mesh.vertices.size() && i2 < mesh.vertices.size() &&
            i0 != i1 && i1 != i2 && i0 != i2)
        {
            mesh.tris.push_back({ i0, i2, i1, {} });
        }
    }
    if (mesh.tris.empty()) {
        mesh.vertices.clear();
        return false;
    }
    FinalizeMeshBoundsAndNormals(mesh);
    return mesh.loadedOk;
}

} // namespace Formats
