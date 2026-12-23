#pragma once
#include "../common/MeshBuild3D.h"
#include "XPlaneObj8Mesh.h"
// Obj.h — Wavefront OBJ (.obj) reader (delegates X-Plane OBJ8 `.obj` headers to XPlaneObj8Mesh.h).

namespace Formats {

inline bool ParseObjFile(const std::wstring& ext, const std::vector<uint8_t>& buf, uint64_t fileSize, LoadedMesh3D& mesh,
                 uint64_t generation, const std::atomic<uint64_t>* activeGen) {
    using MeshBuild3D::FinalizeMeshBoundsAndNormals;
    (void)generation; (void)activeGen;
    if (ext != L".obj" || buf.empty()) return false;

    // 1. Delegate Laminar Research X-Plane 8+ `.obj` (`I\n800\nOBJ` / `A\n800\nOBJ`) to XPlaneObj8Mesh
    if (DetailXPlaneObj8::IsXPlaneObj8Header(buf.data(), buf.size())) {
        if (!ParseXPlaneObj8Mesh(buf.data(), buf.size(), mesh)) return false;
        FinalizeMeshBoundsAndNormals(mesh);
        return mesh.loadedOk;
    }

    // 2. Reject binary NUL garbage
    const size_t nulScan = std::min<size_t>(buf.size(), 4096u);
    for (size_t i = 0; i < nulScan; ++i) {
        if (buf[i] == 0) return false;
    }

    mesh.vertices.clear();
    mesh.tris.clear();
    mesh.formatName = L"Wavefront OBJ";

    std::string_view sv = ReaderText::StripUtf8Bom(
        std::string_view(reinterpret_cast<const char*>(buf.data()), buf.size()));
    // Only the start of a big file was read: its last line may be cut short ("v 1.5 2."), so leave it out
    if (fileSize > buf.size()) {
        const size_t lastNl = sv.find_last_of('\n');
        if (lastNl != std::string_view::npos) sv = sv.substr(0, lastNl + 1);
    }
    mesh.vertices.reserve(8192);
    mesh.tris.reserve(16384);

    std::vector<uint32_t> facePoly;
    facePoly.reserve(16);
    std::vector<std::pair<uint32_t, uint32_t>> lineSegs;
    std::vector<uint32_t> pointElems;
    std::string joinedLine;

    size_t pos = 0;
    while (pos < sv.size()) {
        std::string_view ln;
        if (!ReaderText::NextLineSv(sv, pos, ln)) break;

        // Join backslash `\` line continuations
        std::string_view trimmedRight = ln;
        while (!trimmedRight.empty() && (trimmedRight.back() == ' ' || trimmedRight.back() == '\t')) {
            trimmedRight.remove_suffix(1);
        }
        if (!trimmedRight.empty() && trimmedRight.back() == '\\') {
            joinedLine.assign(trimmedRight.data(), trimmedRight.size() - 1u);
            while (pos < sv.size() && joinedLine.size() < 65536u) {
                joinedLine.push_back(' ');
                std::string_view nextPart;
                if (!ReaderText::NextLineSv(sv, pos, nextPart)) break;
                while (!nextPart.empty() && (nextPart.back() == ' ' || nextPart.back() == '\t')) {
                    nextPart.remove_suffix(1);
                }
                if (!nextPart.empty() && nextPart.back() == '\\') {
                    joinedLine.append(nextPart.data(), nextPart.size() - 1u);
                } else {
                    joinedLine.append(nextPart.data(), nextPart.size());
                    break;
                }
            }
            ln = joinedLine;
        }

        // Strip '#' comments and leading whitespace
        const size_t hashPos = ln.find('#');
        if (hashPos != std::string_view::npos) ln = ln.substr(0, hashPos);
        ln = ReaderText::TrimCrTabSpace(ln);
        if (ln.empty()) continue;

        if (ln.size() >= 2u && ln[0] == 'v' && (ln[1] == ' ' || ln[1] == '\t')) {
            std::string_view rest = ln.substr(2);
            std::string_view tx, ty, tz, tw;
            float vx = 0.0f, vy = 0.0f, vz = 0.0f;
            if (!ReaderText::NextTokenSv(rest, tx) || !ReaderText::ParseFloatSv(tx, vx) ||
                !ReaderText::NextTokenSv(rest, ty) || !ReaderText::ParseFloatSv(ty, vy) ||
                !ReaderText::NextTokenSv(rest, tz) || !ReaderText::ParseFloatSv(tz, vz))
            {
                mesh.vertices.clear();
                mesh.tris.clear();
                return false;
            }
            // Optional 4th homogeneous coordinate `w` (only if not followed by vertex-color RGB `v x y z r g b`)
            if (ReaderText::NextTokenSv(rest, tw)) {
                std::string_view extraColorTok;
                if (!ReaderText::NextTokenSv(rest, extraColorTok)) {
                    float vw = 1.0f;
                    if (ReaderText::ParseFloatSv(tw, vw) && std::fabs(vw) > 1e-6f && std::fabs(vw - 1.0f) > 1e-6f) {
                        vx /= vw; vy /= vw; vz /= vw;
                    }
                }
            }
            mesh.vertices.push_back({ vx, vy, vz });
        } else if (ln.size() >= 2u && (ln[0] == 'f' || ln[0] == 'l' || ln[0] == 'p') && (ln[1] == ' ' || ln[1] == '\t')) {
            const char elemKind = ln[0];
            facePoly.clear();
            std::string_view rest = ln.substr(2);
            std::string_view tok;
            while (ReaderText::NextTokenSv(rest, tok)) {
                const size_t slash = tok.find('/');
                const std::string_view vPart = (slash != std::string_view::npos) ? tok.substr(0, slash) : tok;
                int64_t idx = 0;
                if (!ReaderText::ParseInt64Sv(vPart, idx) || idx == 0) {
                    mesh.vertices.clear();
                    mesh.tris.clear();
                    return false;
                }
                const int64_t vIdx = (idx > 0) ? (idx - 1)
                                               : (static_cast<int64_t>(mesh.vertices.size()) + idx);
                if (vIdx >= 0 && static_cast<size_t>(vIdx) < mesh.vertices.size()) {
                    facePoly.push_back(static_cast<uint32_t>(vIdx));
                } else {
                    mesh.vertices.clear();
                    mesh.tris.clear();
                    return false;
                }
            }
            if (elemKind == 'l') {
                for (size_t i = 0; i + 1 < facePoly.size() && lineSegs.size() < 200000; ++i) {
                    lineSegs.emplace_back(facePoly[i], facePoly[i + 1]);
                }
            } else if (elemKind == 'p') {
                for (uint32_t vi : facePoly) {
                    if (pointElems.size() < 100000) pointElems.push_back(vi);
                }
            } else {
                for (size_t i = 1; i + 1 < facePoly.size(); ++i) {
                    if (facePoly[0] != facePoly[i] && facePoly[i] != facePoly[i + 1] && facePoly[0] != facePoly[i + 1]) {
                        mesh.tris.push_back({ facePoly[0], facePoly[i], facePoly[i + 1], {} });
                    }
                }
            }
        }
    }

    if ((!lineSegs.empty() || (!pointElems.empty() && mesh.tris.empty())) && !mesh.vertices.empty()) {
        Vec3f lo = mesh.vertices[0], hi = lo;
        for (const auto& v : mesh.vertices) {
            lo = { std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z) };
            hi = { std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z) };
        }
        const float span = std::max({ hi.x - lo.x, hi.y - lo.y, hi.z - lo.z, 1e-3f });
        const size_t baseCount = mesh.vertices.size();
        for (const auto& seg : lineSegs) {
            if (seg.first >= baseCount || seg.second >= baseCount) continue;
            Vec3f a = mesh.vertices[seg.first], b = mesh.vertices[seg.second];
            MeshBuild3D::EmitEdgeStrut(mesh, a, b, span * 0.004f);
        }
        if (mesh.tris.empty() && !pointElems.empty()) {
            const float ptRad = span * 0.012f;
            for (uint32_t pi : pointElems) {
                if (pi >= baseCount) continue;
                Vec3f pt = mesh.vertices[pi];
                MeshBuild3D::EmitOctahedron(mesh, pt, ptRad);
            }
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
