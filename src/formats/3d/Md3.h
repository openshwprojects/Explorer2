#pragma once
#include "../common/MeshBuild3D.h"
// Md3.h — Quake III MD3 (.md3) reader for the 3D viewer.

namespace Formats {

inline bool ParseMd3File(const std::wstring& ext, const std::vector<uint8_t>& buf, uint64_t fileSize, LoadedMesh3D& mesh,
                 uint64_t generation, const std::atomic<uint64_t>* activeGen) {
    using MeshBuild3D::FinalizeMeshBoundsAndNormals;
    (void)fileSize; (void)generation; (void)activeGen;
    if (ext != L".md3" && (buf.size() < 108 || std::memcmp(buf.data(), "IDP3", 4) != 0)) return false;
    if (buf.size() < 108 || std::memcmp(buf.data(), "IDP3", 4) != 0) return false;

    const int32_t version     = ByteIO::RdI32LE(buf.data() + 4);
    const int32_t numFrames   = ByteIO::RdI32LE(buf.data() + 76);
    const int32_t numSurfaces = ByteIO::RdI32LE(buf.data() + 84);
    const int32_t ofsSurfaces = ByteIO::RdI32LE(buf.data() + 100);
    if (version != 15 || numSurfaces <= 0 || numSurfaces > 1024 ||
        ofsSurfaces < 108 || static_cast<uint64_t>(ofsSurfaces) >= buf.size())
    {
        return false;
    }

    std::string modelName;
    for (size_t i = 0; i < 64u; ++i) {
        const uint8_t c = buf[8u + i];
        if (c == 0u) break;
        if (c >= 0x20u && c <= 0x7Eu) modelName.push_back(static_cast<char>(c));
    }

    mesh.vertices.clear();
    mesh.tris.clear();
    mesh.formatName = modelName.empty()
        ? L"Quake III Model (.md3)"
        : (L"Quake III Model (.md3 \u2014 " + PathUtils::Utf8ToWide(modelName) + L")");
    mesh.animFrameCount = static_cast<size_t>(std::max<int32_t>(1, numFrames));

    uint64_t surfOff = static_cast<uint64_t>(ofsSurfaces);
    for (int32_t s = 0; s < numSurfaces && surfOff + 108ULL <= buf.size(); ++s) {
        const uint8_t* sp = buf.data() + static_cast<size_t>(surfOff);
        if (std::memcmp(sp, "IDP3", 4) != 0) break;

        const int32_t sVerts  = ByteIO::RdI32LE(sp + 80);
        const int32_t sTris   = ByteIO::RdI32LE(sp + 84);
        const int32_t ofsTris = ByteIO::RdI32LE(sp + 88);
        const int32_t ofsXyz  = ByteIO::RdI32LE(sp + 100);
        const int32_t ofsEnd  = ByteIO::RdI32LE(sp + 104);

        if (sVerts > 0 && sVerts <= 65536 && sTris > 0 && sTris <= 131072 &&
            ofsXyz >= 108 && ofsTris >= 108)
        {
            const uint64_t xyzEnd  = surfOff + static_cast<uint64_t>(ofsXyz)  + static_cast<uint64_t>(sVerts) * 8ULL;
            const uint64_t trisEnd = surfOff + static_cast<uint64_t>(ofsTris) + static_cast<uint64_t>(sTris)  * 12ULL;
            if (xyzEnd <= buf.size() && trisEnd <= buf.size()) {
                const uint32_t baseV = static_cast<uint32_t>(mesh.vertices.size());
                const uint8_t* vp = sp + static_cast<size_t>(ofsXyz);
                for (int32_t v = 0; v < sVerts; ++v) {
                    const int16_t x = ByteIO::RdI16LE(vp + static_cast<size_t>(v) * 8u + 0u);
                    const int16_t y = ByteIO::RdI16LE(vp + static_cast<size_t>(v) * 8u + 2u);
                    const int16_t z = ByteIO::RdI16LE(vp + static_cast<size_t>(v) * 8u + 4u);
                    mesh.vertices.push_back({ x / 64.0f, z / 64.0f, -y / 64.0f });
                }
                const uint8_t* tp = sp + static_cast<size_t>(ofsTris);
                for (int32_t t = 0; t < sTris; ++t) {
                    const int32_t i0 = ByteIO::RdI32LE(tp + static_cast<size_t>(t) * 12u + 0u);
                    const int32_t i1 = ByteIO::RdI32LE(tp + static_cast<size_t>(t) * 12u + 4u);
                    const int32_t i2 = ByteIO::RdI32LE(tp + static_cast<size_t>(t) * 12u + 8u);
                    if (i0 >= 0 && i0 < sVerts && i1 >= 0 && i1 < sVerts && i2 >= 0 && i2 < sVerts &&
                        i0 != i1 && i1 != i2 && i0 != i2)
                    {
                        mesh.tris.push_back({ baseV + static_cast<uint32_t>(i0),
                                              baseV + static_cast<uint32_t>(i2),
                                              baseV + static_cast<uint32_t>(i1), {} });
                    }
                }
            }
        }
        if (ofsEnd < 108) break;
        surfOff += static_cast<uint64_t>(ofsEnd);
    }
    if (mesh.tris.empty()) {
        mesh.vertices.clear();
        return false;
    }
    FinalizeMeshBoundsAndNormals(mesh);
    return mesh.loadedOk;
}

} // namespace Formats
