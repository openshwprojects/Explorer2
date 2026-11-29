#pragma once
#include "../common/MeshBuild3D.h"
// Stl.h — STL, binary and ASCII (.stl) reader for the 3D viewer.

namespace Formats {

inline bool ParseStlFile(const std::wstring& ext, const std::vector<uint8_t>& buf, uint64_t fileSize, LoadedMesh3D& mesh,
                 uint64_t generation, const std::atomic<uint64_t>* activeGen) {
    using MeshBuild3D::FinalizeMeshBoundsAndNormals;
    if (ext != L".stl" || buf.size() < 15) return false;

    const size_t nulScan = std::min<size_t>(buf.size(), 4096u);
    bool hasBinaryNul = false;
    for (size_t i = 0; i < nulScan; ++i) {
        if (buf[i] == 0) { hasBinaryNul = true; break; }
    }

    bool isBinaryStl = false;
    if (buf.size() >= 84) {
        const uint32_t triCount = ByteIO::RdU32LE(buf.data() + 80);
        const uint64_t expectedBytes = 84ULL + static_cast<uint64_t>(triCount) * 50ULL;
        // Many CAD exporters write "solid ..." into the 80-byte binary header (and may append trailing pad bytes)
        if (triCount > 0 &&
            (expectedBytes == fileSize ||
             expectedBytes == buf.size() ||
             (buf.size() >= expectedBytes && std::memcmp(buf.data(), "solid", 5) != 0) ||
             (buf.size() >= expectedBytes && (buf.size() - expectedBytes) <= 256u && hasBinaryNul)))
        {
            isBinaryStl = true;
        }
    }

    mesh.vertices.clear();
    mesh.tris.clear();

    if (isBinaryStl) {
        mesh.formatName = L"STL (Binary)";
        const uint32_t triCount = ByteIO::RdU32LE(buf.data() + 80);
        constexpr size_t kMaxBinaryStlTris = 5000000u;
        const size_t availTris = std::min<size_t>({ static_cast<size_t>(triCount), (buf.size() - 84u) / 50u, kMaxBinaryStlTris });
        if (availTris == 0) return false;

        mesh.vertices.reserve(std::min<size_t>(availTris * 3u, 65536u * 3u));
        mesh.tris.reserve(std::min<size_t>(availTris, 65536u));

        for (size_t t = 0; t < availTris; ++t) {
            if ((t & 4095u) == 0u && activeGen && activeGen->load() != generation) return true;
            const uint8_t* rec = buf.data() + 84u + t * 50u;
            float v[9] = {};
            bool finiteTri = true;
            for (int k = 0; k < 9; ++k) {
                v[k] = ByteIO::RdF32LE(rec + 12u + static_cast<size_t>(k) * 4u);
                if (!std::isfinite(v[k])) { finiteTri = false; break; }
            }
            if (!finiteTri) continue;
            // Convert Z-up CAD convention to right-handed Y-up studio convention
            const uint32_t baseIdx = static_cast<uint32_t>(mesh.vertices.size());
            mesh.vertices.push_back({ v[0], v[2], -v[1] });
            mesh.vertices.push_back({ v[3], v[5], -v[4] });
            mesh.vertices.push_back({ v[6], v[8], -v[7] });
            mesh.tris.push_back({ baseIdx, baseIdx + 1u, baseIdx + 2u, {} });
        }
        if (mesh.tris.empty()) {
            mesh.vertices.clear();
            return false;
        }
        FinalizeMeshBoundsAndNormals(mesh);
        return mesh.loadedOk;
    }

    // ASCII STL: reject binary NULs and require case-insensitive "solid" keyword
    if (hasBinaryNul) return false;

    std::string_view sv = ReaderText::StripUtf8Bom(
        std::string_view(reinterpret_cast<const char*>(buf.data()), buf.size()));
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    if (!ReaderText::StartsWithCI(sv, "solid")) return false;

    mesh.formatName = L"STL (ASCII)";
    Vec3f facetVerts[3] = {};
    int facetVertCount = 0;

    size_t pos = 0;
    while (pos < sv.size()) {
        std::string_view ln;
        if (!ReaderText::NextLineSv(sv, pos, ln)) break;
        ln = ReaderText::TrimCrTabSpace(ln);
        if (ln.empty()) continue;

        if (ln.size() >= 7u && ReaderText::StartsWithCI(ln, "vertex") && (ln[6] == ' ' || ln[6] == '\t')) {
            std::string_view rest = ln.substr(6);
            std::string_view tx, ty, tz;
            float vx = 0.0f, vy = 0.0f, vz = 0.0f;
            if (!ReaderText::NextTokenSv(rest, tx) || !ReaderText::ParseFloatSv(tx, vx) ||
                !ReaderText::NextTokenSv(rest, ty) || !ReaderText::ParseFloatSv(ty, vy) ||
                !ReaderText::NextTokenSv(rest, tz) || !ReaderText::ParseFloatSv(tz, vz))
            {
                mesh.vertices.clear();
                mesh.tris.clear();
                return false;
            }
            if (facetVertCount < 3) {
                facetVerts[facetVertCount++] = { vx, vz, -vy };
                if (facetVertCount == 3) {
                    const uint32_t b = static_cast<uint32_t>(mesh.vertices.size());
                    mesh.vertices.push_back(facetVerts[0]);
                    mesh.vertices.push_back(facetVerts[1]);
                    mesh.vertices.push_back(facetVerts[2]);
                    mesh.tris.push_back({ b, b + 1u, b + 2u, {} });
                    facetVertCount = 0;
                }
            }
        } else if (ReaderText::StartsWithCI(ln, "endfacet")) {
            facetVertCount = 0;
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
