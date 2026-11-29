#pragma once
// TetGenPolyBoundary.h — Shewchuk TetGen 3D Piecewise Linear Complex (.poly) Reader

namespace Formats {

inline bool ParseTetGenPolyBoundary(const uint8_t* data, size_t size, LoadedMesh3D& outMesh) {
    if (!data || size < 16u) return false;
    std::string_view sv(reinterpret_cast<const char*>(data), size);
    if (sv.find('\0') != std::string_view::npos) return false;
    sv = ReaderText::StripUtf8Bom(sv);

    size_t pos = 0u;
    auto nextDataLine = [&](std::string_view& outLn) -> bool {
        std::string_view raw;
        while (ReaderText::NextLineSv(sv, pos, raw)) {
            const size_t hp = raw.find('#');
            if (hp != std::string_view::npos) raw = raw.substr(0, hp);
            raw = ReaderText::TrimSv(raw);
            if (!raw.empty()) {
                outLn = raw;
                return true;
            }
        }
        return false;
    };

    // Part 1: <# of points> <dimension (must be 3)> [# of attributes] [boundary markers]
    std::string_view ln;
    if (!nextDataLine(ln)) return false;
    std::string_view nPtsS, dimS;
    int nPts = 0, dim = 0;
    if (!ReaderText::NextTokenSv(ln, nPtsS) || !ReaderText::NextTokenSv(ln, dimS) ||
        !ReaderText::ParseIntSv(nPtsS, nPts) || !ReaderText::ParseIntSv(dimS, dim))
    {
        return false;
    }
    if (dim != 3 || nPts < 3 || nPts > 1000000) return false;

    std::vector<Vec3f> nodes(static_cast<size_t>(nPts));
    int firstNodeId = 1;
    for (int i = 0; i < nPts; ++i) {
        if (!nextDataLine(ln)) return false;
        std::string_view idS, xS, yS, zS;
        int nid = 0;
        float x = 0, y = 0, z = 0;
        if (!ReaderText::NextTokenSv(ln, idS) || !ReaderText::NextTokenSv(ln, xS) ||
            !ReaderText::NextTokenSv(ln, yS)  || !ReaderText::NextTokenSv(ln, zS) ||
            !ReaderText::ParseIntSv(idS, nid) || !ReaderText::ParseFloatSv(xS, x) ||
            !ReaderText::ParseFloatSv(yS, y)  || !ReaderText::ParseFloatSv(zS, z))
        {
            return false;
        }
        if (i == 0) firstNodeId = (nid == 0) ? 0 : 1;
        nodes[static_cast<size_t>(i)] = { x, y, z };
    }

    // Part 2: <# of facets> <boundary markers (0 or 1)>
    if (!nextDataLine(ln)) return false;
    std::string_view nFacetsS;
    int nFacets = 0;
    if (!ReaderText::NextTokenSv(ln, nFacetsS) || !ReaderText::ParseIntSv(nFacetsS, nFacets) ||
        nFacets <= 0 || nFacets > 1000000)
    {
        return false;
    }

    for (int f = 0; f < nFacets; ++f) {
        if (!nextDataLine(ln)) return false;
        std::string_view nPolysS, nHolesS;
        int nPolys = 0, nHoles = 0;
        if (!ReaderText::NextTokenSv(ln, nPolysS) || !ReaderText::ParseIntSv(nPolysS, nPolys) ||
            nPolys <= 0 || nPolys > 1024)
        {
            return false;
        }
        if (ReaderText::NextTokenSv(ln, nHolesS)) {
            ReaderText::ParseIntSv(nHolesS, nHoles);
        }

        for (int p = 0; p < nPolys; ++p) {
            if (!nextDataLine(ln)) return false;
            std::string_view nvS;
            int nv = 0;
            if (!ReaderText::NextTokenSv(ln, nvS) || !ReaderText::ParseIntSv(nvS, nv) || nv < 3 || nv > 512) {
                return false;
            }
            std::vector<Vec3f> ring;
            ring.reserve(static_cast<size_t>(nv));
            for (int k = 0; k < nv; ++k) {
                std::string_view viS;
                int vi = 0;
                if (!ReaderText::NextTokenSv(ln, viS)) {
                    // Polygon vertex indices may wrap across lines in TetGen .poly
                    if (!nextDataLine(ln) || !ReaderText::NextTokenSv(ln, viS)) return false;
                }
                if (!ReaderText::ParseIntSv(viS, vi)) return false;
                const int zeroIdx = vi - firstNodeId;
                if (zeroIdx < 0 || zeroIdx >= nPts) return false;
                ring.push_back(nodes[static_cast<size_t>(zeroIdx)]);
            }
            MeshBuild3D::EmitPlanarPolygon(outMesh, ring, {});
        }

        for (int h = 0; h < std::max(0, std::min(nHoles, 1024)); ++h) {
            if (!nextDataLine(ln)) break; // hole point line: <hole#> <x> <y> <z>
        }
    }

    if (outMesh.vertices.empty() || outMesh.tris.empty()) return false;
    outMesh.formatName = L"TetGen 3D PLC Boundary (.poly)";
    MeshBuild3D::FinalizeMeshBoundsAndNormals(outMesh);
    return outMesh.loadedOk;
}

} // namespace Formats
