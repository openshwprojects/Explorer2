#pragma once
// AflrUgridMesh.h — NASA / MSU SimCenter AFLR3 Unstructured CFD Grid (.ugrid) Reader

namespace Formats {

inline bool ParseAflrUgridMesh(const uint8_t* data, size_t size, LoadedMesh3D& outMesh) {
    if (!data || size < 20u) return false;
    std::string_view sv(reinterpret_cast<const char*>(data), size);

    // Support ASCII .ugrid: 7 header integers: nNodes nTri nQuad nTet nPyr nPri nHex
    if (sv.find('\0') != std::string_view::npos) return false;
    sv = ReaderText::StripUtf8Bom(sv);

    size_t pos = 0u;
    auto nextTok = [&](std::string_view& outTok) -> bool {
        while (pos < sv.size()) {
            while (pos < sv.size() && static_cast<unsigned char>(sv[pos]) <= 0x20u) ++pos;
            if (pos >= sv.size()) return false;
            if (sv[pos] == '#') {
                while (pos < sv.size() && sv[pos] != '\n') ++pos;
                continue;
            }
            const size_t s = pos;
            while (pos < sv.size() && static_cast<unsigned char>(sv[pos]) > 0x20u) ++pos;
            outTok = sv.substr(s, pos - s);
            return true;
        }
        return false;
    };
    auto nextInt = [&](int& v) -> bool {
        std::string_view t;
        return nextTok(t) && ReaderText::ParseIntSv(t, v);
    };
    auto nextFlt = [&](float& f) -> bool {
        std::string_view t;
        return nextTok(t) && ReaderText::ParseFloatSv(t, f);
    };

    int hdr[7]{};
    for (int i = 0; i < 7; ++i) {
        if (!nextInt(hdr[i]) || hdr[i] < 0) return false;
    }
    const int nNodes = hdr[0], nTri = hdr[1], nQuad = hdr[2];
    const int nTet   = hdr[3], nPyr = hdr[4], nPri  = hdr[5], nHex = hdr[6];
    const int64_t totalElems = static_cast<int64_t>(nTri) + nQuad + nTet + nPyr + nPri + nHex;
    if (nNodes < 3 || nNodes > 1000000 || totalElems <= 0 || totalElems > 2000000) return false;

    std::vector<Vec3f> nodes(static_cast<size_t>(nNodes));
    for (int i = 0; i < nNodes; ++i) {
        if (!nextFlt(nodes[static_cast<size_t>(i)].x) ||
            !nextFlt(nodes[static_cast<size_t>(i)].y) ||
            !nextFlt(nodes[static_cast<size_t>(i)].z))
        {
            return false;
        }
    }

    auto readNodeIdx = [&](uint32_t& outIdx) -> bool {
        int id1 = 0;
        if (!nextInt(id1) || id1 < 1 || id1 > nNodes) return false;
        outIdx = static_cast<uint32_t>(id1 - 1);
        return true;
    };

    FemSolidSurface::FemSurfaceBuilder builder;
    builder.ReserveElements(static_cast<size_t>(std::min<int64_t>(totalElems, 262144)));

    // 1. Boundary triangles (nTri * 3, 1-based)
    for (int i = 0; i < nTri; ++i) {
        uint32_t a = 0, b = 0, c = 0;
        if (!readNodeIdx(a) || !readNodeIdx(b) || !readNodeIdx(c)) return false;
        builder.AddTriShell(a, b, c);
    }
    // 2. Boundary quads (nQuad * 4, 1-based)
    for (int i = 0; i < nQuad; ++i) {
        uint32_t a = 0, b = 0, c = 0, d = 0;
        if (!readNodeIdx(a) || !readNodeIdx(b) || !readNodeIdx(c) || !readNodeIdx(d)) return false;
        builder.AddQuadShell(a, b, c, d);
    }
    // 3. Surface boundary IDs (nTri + nQuad integers)
    for (int i = 0; i < nTri + nQuad; ++i) {
        int surfId = 0;
        if (!nextInt(surfId)) return false;
    }
    // 4. Volume tetrahedra (4), pyramids (5), prisms/wedges (6), hexahedra (8)
    for (int i = 0; i < nTet; ++i) {
        uint32_t n[4]{};
        for (int k = 0; k < 4; ++k) if (!readNodeIdx(n[k])) return false;
        builder.AddTet4(n);
    }
    for (int i = 0; i < nPyr; ++i) {
        uint32_t n[5]{};
        for (int k = 0; k < 5; ++k) if (!readNodeIdx(n[k])) return false;
        builder.AddPyramid5(n);
    }
    for (int i = 0; i < nPri; ++i) {
        uint32_t n[6]{};
        for (int k = 0; k < 6; ++k) if (!readNodeIdx(n[k])) return false;
        builder.AddWedge6(n);
    }
    for (int i = 0; i < nHex; ++i) {
        uint32_t n[8]{};
        for (int k = 0; k < 8; ++k) if (!readNodeIdx(n[k])) return false;
        builder.AddHex8(n);
    }

    if (!builder.EmitBoundaryToMesh(nodes, outMesh)) return false;
    outMesh.formatName = L"AFLR3 Unstructured CFD Grid (.ugrid)";
    MeshBuild3D::FinalizeMeshBoundsAndNormals(outMesh);
    return outMesh.loadedOk;
}

} // namespace Formats
