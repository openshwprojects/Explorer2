#pragma once
// GammaInriaMeshb.h — INRIA Gamma3 / libMeshb Binary Finite-Element Mesh (.meshb) Reader

namespace Formats {

inline bool ParseGammaInriaMeshb(const uint8_t* data, size_t size, LoadedMesh3D& outMesh) {
    // Header: [magic=1:u32][version=1..4:u32][kw=3(GmfDimension):u32][endPos:u32|u64][dim=2|3:u32]
    if (!data || size < 24u) return false;

    const uint32_t mLE = ByteIO::RdU32LE(data);
    const uint32_t mBE = ByteIO::RdU32BE(data);
    if (mLE != 1u && mBE != 1u) return false;
    const bool be = (mBE == 1u && mLE != 1u);

    auto rdU32 = [&](size_t o) { return ByteIO::RdU32(data + o, be); };
    auto rdU64 = [&](size_t o) { return ByteIO::RdU64(data + o, be); };
    auto rdF32 = [&](size_t o) { return ByteIO::RdF32(data + o, be); };
    auto rdF64 = [&](size_t o) { return ByteIO::RdF64(data + o, be); };

    const uint32_t version = rdU32(4u);
    if (version < 1u || version > 4u) return false;
    const bool isDoubleCoords = (version >= 2u);
    const bool is64BitPos     = (version >= 3u);
    const bool is64BitCount   = (version >= 4u);

    size_t pos = 8u;
    int dimension = 0;
    std::vector<Vec3f> nodes;
    FemSolidSurface::FemSurfaceBuilder builder;

    while (size - pos >= 4u) {
        const uint32_t kwCode = rdU32(pos);
        pos += 4u;
        if (kwCode == 54u) break; // GmfEnd = 54

        const size_t posWidth = is64BitPos ? 8u : 4u;
        if (size - pos < posWidth) return false;
        const uint64_t nextPos = is64BitPos ? rdU64(pos) : rdU32(pos);
        pos += posWidth;
        if (nextPos != 0ULL && (nextPos < pos || nextPos > size)) return false;

        if (kwCode == 3u) { // GmfDimension = 3
            if (size - pos < 4u) return false;
            dimension = static_cast<int>(rdU32(pos));
            if (dimension != 2 && dimension != 3) return false;
            pos = (nextPos != 0ULL) ? static_cast<size_t>(nextPos) : (pos + 4u);
            continue;
        }

        if (nextPos == 0ULL) return false; // non-dimension blocks require valid nextPos

        auto readCount = [&](uint64_t& outCnt) -> bool {
            const size_t cw = is64BitCount ? 8u : 4u;
            if (nextPos - pos < cw) return false;
            outCnt = is64BitCount ? rdU64(pos) : rdU32(pos);
            pos += cw;
            return true;
        };

        if (kwCode == 4u) { // GmfVertices = 4
            if (dimension != 2 && dimension != 3) return false;
            uint64_t nVerts = 0;
            if (!readCount(nVerts) || nVerts == 0ULL || nVerts > 2000000ULL) return false;
            const size_t coordBytes = (isDoubleCoords ? 8u : 4u) * static_cast<size_t>(dimension);
            const size_t refBytes   = is64BitCount ? 8u : 4u;
            const size_t stride     = coordBytes + refBytes;
            if (nVerts * stride > nextPos - pos) return false;
            nodes.resize(static_cast<size_t>(nVerts));
            for (size_t i = 0; i < static_cast<size_t>(nVerts); ++i) {
                const size_t vo = pos + i * stride;
                float x = 0, y = 0, z = 0;
                if (isDoubleCoords) {
                    x = static_cast<float>(rdF64(vo + 0u));
                    y = static_cast<float>(rdF64(vo + 8u));
                    z = (dimension == 3) ? static_cast<float>(rdF64(vo + 16u)) : 0.0f;
                } else {
                    x = rdF32(vo + 0u);
                    y = rdF32(vo + 4u);
                    z = (dimension == 3) ? rdF32(vo + 8u) : 0.0f;
                }
                if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return false;
                nodes[i] = { x, y, z };
            }
        } else if (kwCode == 5u || kwCode == 6u || kwCode == 7u || kwCode == 8u ||
                   kwCode == 9u || kwCode == 10u || kwCode == 49u)
        {
            // 5=Edges(2), 6=Triangles(3), 7=Quads(4), 8=Tetrahedra(4), 9=Prisms(6), 10=Hexahedra(8), 49=Pyramids(5)
            const size_t nPerElem = (kwCode == 5u) ? 2u : (kwCode == 6u ? 3u : ((kwCode == 7u || kwCode == 8u) ? 4u
                                  : (kwCode == 49u ? 5u : (kwCode == 9u ? 6u : 8u))));
            uint64_t nElems = 0;
            if (!readCount(nElems) || nElems > 4000000ULL) return false;
            const size_t idxW   = is64BitCount ? 8u : 4u;
            const size_t stride = (nPerElem + 1u) * idxW; // +1 for domain reference tag
            if (nElems * stride > nextPos - pos) return false;

            for (size_t e = 0; e < static_cast<size_t>(nElems); ++e) {
                const size_t eo = pos + e * stride;
                uint32_t v[8]{};
                bool okIdx = true;
                for (size_t k = 0; k < nPerElem; ++k) {
                    const uint64_t idx1 = is64BitCount ? rdU64(eo + k * 8u) : rdU32(eo + k * 4u);
                    if (idx1 < 1ULL || idx1 > nodes.size()) { okIdx = false; break; }
                    v[k] = static_cast<uint32_t>(idx1 - 1ULL); // libMeshb indices are 1-based!
                }
                if (!okIdx) continue;
                if      (kwCode == 5u)  builder.AddBeamEdge(v[0], v[1]);
                else if (kwCode == 6u)  builder.AddTriShell(v[0], v[1], v[2]);
                else if (kwCode == 7u)  builder.AddQuadShell(v[0], v[1], v[2], v[3]);
                else if (kwCode == 8u)  builder.AddTet4(v);
                else if (kwCode == 9u)  builder.AddWedge6(v);
                else if (kwCode == 10u) builder.AddHex8(v);
                else if (kwCode == 49u) builder.AddPyramid5(v);
            }
        }

        pos = static_cast<size_t>(nextPos);
    }

    if (nodes.empty() || !builder.EmitBoundaryToMesh(nodes, outMesh)) return false;
    outMesh.formatName = L"INRIA Gamma Binary Mesh (.meshb v" + std::to_wstring(version) + L")";
    MeshBuild3D::FinalizeMeshBoundsAndNormals(outMesh);
    return outMesh.loadedOk;
}

} // namespace Formats
