#pragma once
// Ac3dMesh.h — AC3D (.ac — "AC3Db" / "AC3Dc") Hierarchical 3D Model Reader
#include "../common/MeshFormatCommon.h"

namespace Formats {

inline bool ParseAc3dMesh(const uint8_t* data, size_t size, const std::wstring& ext, LoadedMesh3D& mesh) {
    if (!data || size < 5) return false;
    const size_t nulScan = std::min<size_t>(size, 8192u);
    for (size_t i = 0; i < nulScan; ++i) {
        if (data[i] == 0u) return false;
    }

    std::string_view sv = ReaderText::StripUtf8Bom(
        std::string_view(reinterpret_cast<const char*>(data), size));
    if (ext != L".ac" && (sv.size() < 5 || sv.substr(0, 4) != "AC3D")) return false;
    if (sv.size() < 5 || sv.substr(0, 4) != "AC3D") return false;

    mesh.vertices.clear();
    mesh.tris.clear();
    mesh.formatName = L"AC3D Model (.ac)";

    size_t pos = 0;
    std::string_view hdrLine;
    ReaderText::NextLineSv(sv, pos, hdrLine);

    auto parseObjectNode = [&](auto& self, const float parentMat[16], int depth) -> bool {
        if (depth > 32) return false;

        float loc[3] = { 0.0f, 0.0f, 0.0f };
        float rot[9] = { 1.0f, 0.0f, 0.0f,  0.0f, 1.0f, 0.0f,  0.0f, 0.0f, 1.0f };
        uint32_t objVBase = static_cast<uint32_t>(mesh.vertices.size());
        uint32_t objVCount = 0;
        int curSurfType = 0; // 0=polygon, 1=closed line, 2=open line
        int kidsCount = -1;

        while (pos < sv.size()) {
            std::string_view ln;
            if (!ReaderText::NextLineSv(sv, pos, ln)) break;
            ln = ReaderText::TrimCrTabSpace(ln);
            if (ln.empty()) continue;

            std::string_view rest = ln;
            std::string_view kw;
            if (!ReaderText::NextTokenSv(rest, kw)) continue;

            if (kw == "loc") {
                std::string_view tx, ty, tz;
                ReaderText::NextTokenSv(rest, tx); ReaderText::ParseFloatSv(tx, loc[0]);
                ReaderText::NextTokenSv(rest, ty); ReaderText::ParseFloatSv(ty, loc[1]);
                ReaderText::NextTokenSv(rest, tz); ReaderText::ParseFloatSv(tz, loc[2]);
            } else if (kw == "rot") {
                for (int k = 0; k < 9; ++k) {
                    std::string_view tr;
                    if (ReaderText::NextTokenSv(rest, tr)) ReaderText::ParseFloatSv(tr, rot[k]);
                }
            } else if (kw == "data") {
                std::string_view lenTok;
                int dLen = 0;
                if (ReaderText::NextTokenSv(rest, lenTok) && ReaderText::ParseIntSv(lenTok, dLen) && dLen > 0) {
                    if (static_cast<size_t>(dLen) > sv.size() - pos) return false;
                    pos += static_cast<size_t>(dLen);
                }
            } else if (kw == "numvert") {
                std::string_view nvTok;
                int nv = 0;
                if (!ReaderText::NextTokenSv(rest, nvTok) || !ReaderText::ParseIntSv(nvTok, nv) || nv < 0 || nv > 500000) {
                    return false;
                }
                const float localMat[16] = {
                    rot[0], rot[1], rot[2], loc[0],
                    rot[3], rot[4], rot[5], loc[1],
                    rot[6], rot[7], rot[8], loc[2],
                    0.0f,   0.0f,   0.0f,   1.0f
                };
                float worldMat[16] = {};
                MeshBuild3D::MatMul4RowMajor(parentMat, localMat, worldMat);

                objVBase = static_cast<uint32_t>(mesh.vertices.size());
                objVCount = 0;
                for (int i = 0; i < nv && pos < sv.size(); ++i) {
                    std::string_view vln;
                    if (!ReaderText::NextLineSv(sv, pos, vln)) break;
                    std::string_view vxT, vyT, vzT;
                    float x = 0, y = 0, z = 0;
                    if (!ReaderText::NextTokenSv(vln, vxT) || !ReaderText::ParseFloatSv(vxT, x) ||
                        !ReaderText::NextTokenSv(vln, vyT) || !ReaderText::ParseFloatSv(vyT, y) ||
                        !ReaderText::NextTokenSv(vln, vzT) || !ReaderText::ParseFloatSv(vzT, z))
                    {
                        return false;
                    }
                    const float wx = worldMat[0] * x + worldMat[1] * y + worldMat[2]  * z + worldMat[3];
                    const float wy = worldMat[4] * x + worldMat[5] * y + worldMat[6]  * z + worldMat[7];
                    const float wz = worldMat[8] * x + worldMat[9] * y + worldMat[10] * z + worldMat[11];
                    mesh.vertices.push_back({ wx, wy, wz });
                    ++objVCount;
                }
            } else if (kw == "SURF") {
                std::string_view stTok;
                int sFlags = 0;
                if (ReaderText::NextTokenSv(rest, stTok) && ReaderText::ParseIntSv(stTok, sFlags)) {
                    curSurfType = (sFlags & 0x0Fu);
                }
            } else if (kw == "refs") {
                std::string_view nrTok;
                int nr = 0;
                if (!ReaderText::NextTokenSv(rest, nrTok) || !ReaderText::ParseIntSv(nrTok, nr) || nr < 0 || nr > 65536) {
                    return false;
                }
                std::vector<uint32_t> poly;
                poly.reserve(static_cast<size_t>(std::min(nr, 256)));
                for (int i = 0; i < nr && pos < sv.size(); ++i) {
                    std::string_view rln;
                    if (!ReaderText::NextLineSv(sv, pos, rln)) break;
                    std::string_view viTok;
                    int vidx = -1;
                    if (ReaderText::NextTokenSv(rln, viTok) && ReaderText::ParseIntSv(viTok, vidx) &&
                        vidx >= 0 && static_cast<uint32_t>(vidx) < objVCount)
                    {
                        poly.push_back(objVBase + static_cast<uint32_t>(vidx));
                    }
                }
                if (curSurfType == 1 || curSurfType == 2) {
                    for (size_t k = 0; k + 1 < poly.size(); ++k) {
                        MeshBuild3D::EmitEdgeStrut(mesh, mesh.vertices[poly[k]], mesh.vertices[poly[k + 1]], 0.02f);
                    }
                    if (curSurfType == 1 && poly.size() >= 3) {
                        MeshBuild3D::EmitEdgeStrut(mesh, mesh.vertices[poly.back()], mesh.vertices[poly.front()], 0.02f);
                    }
                } else {
                    for (size_t k = 1; k + 1 < poly.size(); ++k) {
                        if (poly[0] != poly[k] && poly[k] != poly[k + 1] && poly[0] != poly[k + 1]) {
                            mesh.tris.push_back({ poly[0], poly[k], poly[k + 1], {} });
                        }
                    }
                }
            } else if (kw == "kids") {
                std::string_view kTok;
                int kc = 0;
                if (!ReaderText::NextTokenSv(rest, kTok) || !ReaderText::ParseIntSv(kTok, kc) || kc < 0 || kc > 100000) {
                    return false;
                }
                kidsCount = kc;
                break;
            }
        }

        if (kidsCount > 0) {
            const float localMat[16] = {
                rot[0], rot[1], rot[2], loc[0],
                rot[3], rot[4], rot[5], loc[1],
                rot[6], rot[7], rot[8], loc[2],
                0.0f,   0.0f,   0.0f,   1.0f
            };
            float worldMat[16] = {};
            MeshBuild3D::MatMul4RowMajor(parentMat, localMat, worldMat);

            for (int k = 0; k < kidsCount && pos < sv.size(); ++k) {
                // Advance to child's `OBJECT <type>` header
                bool sawObj = false;
                while (pos < sv.size()) {
                    std::string_view cln;
                    if (!ReaderText::NextLineSv(sv, pos, cln)) break;
                    cln = ReaderText::TrimCrTabSpace(cln);
                    if (cln.rfind("OBJECT", 0) == 0) { sawObj = true; break; }
                }
                if (!sawObj) break;
                if (!self(self, worldMat, depth + 1)) return false;
            }
        }
        return true;
    };

    const float kIdentity[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    };
    while (pos < sv.size()) {
        std::string_view ln;
        if (!ReaderText::NextLineSv(sv, pos, ln)) break;
        ln = ReaderText::TrimCrTabSpace(ln);
        if (ln.rfind("OBJECT", 0) == 0) {
            if (!parseObjectNode(parseObjectNode, kIdentity, 0)) break;
        }
    }

    return !mesh.vertices.empty() && !mesh.tris.empty();
}

} // namespace Formats
