#pragma once
// LightWaveLwo.h — LightWave 3D Object (.lwo — IFF LWO2 / LWOB) Reader
#include "../common/MeshFormatCommon.h"

namespace Formats {

// wantLayer: -1 = every layer (a .lwo file opened by itself), else the 0-based LAYR number to keep (a scene's
// "LoadObjectLayer 1 ..." is LAYR 0). outLayersSeen counts the LAYR chunks (LWOB / layer-less LWO2 = 1 layer).
inline bool ParseLightWaveLwoLayer(const uint8_t* data, size_t size, LoadedMesh3D& mesh, int wantLayer, int* outLayersSeen = nullptr) {
    if (outLayersSeen) *outLayersSeen = 0;
    if (!data || size < 20u || std::memcmp(data, "FORM", 4) != 0) return false;
    const bool isLwo2 = (std::memcmp(data + 8u, "LWO2", 4) == 0);
    const bool isLwob = (std::memcmp(data + 8u, "LWOB", 4) == 0);
    if (!isLwo2 && !isLwob) return false;

    mesh.formatName = isLwo2 ? L"LightWave 3D Object (.lwo LWO2)" : L"LightWave 3D Object (.lwo LWOB)";
    size_t pos = 12u;
    uint32_t layerVBase = 0;
    int curLayer = 0;
    int layersSeen = 0;
    std::vector<std::pair<uint32_t, uint32_t>> wireSegs;

    while (size - pos >= 8u) {
        char tag[5] = {};
        std::memcpy(tag, data + pos, 4);
        const uint32_t clen = ByteIO::RdU32BE(data + pos + 4u);
        pos += 8u;
        if (clen > size - pos) break; // 32-bit overflow-safe
        const size_t pend = pos + static_cast<size_t>(clen);
        const bool keepLayer = (wantLayer < 0 || curLayer == wantLayer);

        if (std::memcmp(tag, "LAYR", 4) == 0 && clen >= 2u) {
            curLayer = ByteIO::RdU16BE(data + pos);
            ++layersSeen;
        } else if (std::memcmp(tag, "PNTS", 4) == 0 && keepLayer) {
            layerVBase = static_cast<uint32_t>(mesh.vertices.size());
            const uint32_t numPts = clen / 12u;
            for (uint32_t i = 0; i < numPts && mesh.vertices.size() < 500000u; ++i) {
                const float x = ByteIO::RdF32BE(data + pos + static_cast<size_t>(i) * 12u + 0u);
                const float y = ByteIO::RdF32BE(data + pos + static_cast<size_t>(i) * 12u + 4u);
                const float z = ByteIO::RdF32BE(data + pos + static_cast<size_t>(i) * 12u + 8u);
                if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
                    mesh.vertices.clear();
                    mesh.tris.clear();
                    return false;
                }
                mesh.vertices.push_back({ x, y, z });
            }
        } else if (std::memcmp(tag, "POLS", 4) == 0 && keepLayer) {
            size_t p = pos;
            bool isCurveOrBone = false;
            if (isLwo2) {
                if (pend - p < 4u) { pos = pend + ((clen & 1u) && pend < size ? 1u : 0u); continue; }
                isCurveOrBone = (std::memcmp(data + p, "CURV", 4) == 0 ||
                                 std::memcmp(data + p, "BONE", 4) == 0);
                p += 4u; // 4-byte polygon type ("FACE", "PTCH", "SUBD", "CURV", "BONE")
            }

            std::vector<uint32_t> poly;
            auto emitPoly = [&](const std::vector<uint32_t>& pl) {
                if (isCurveOrBone || pl.size() == 2u) {
                    for (size_t i = 0; i + 1 < pl.size() && wireSegs.size() < 100000u; ++i) {
                        wireSegs.emplace_back(pl[i], pl[i + 1]);
                    }
                } else {
                    for (size_t i = 1; i + 1 < pl.size(); ++i) {
                        if (pl[0] != pl[i] && pl[i] != pl[i + 1] && pl[0] != pl[i + 1]) {
                            mesh.tris.push_back({ pl[0], pl[i], pl[i + 1], {} });
                        }
                    }
                }
            };

            while (pend - p >= 2u && mesh.tris.size() < 500000u) {
                const uint16_t numVerts = ByteIO::RdU16BE(data + p) & 0x03FFu;
                p += 2u;
                poly.clear();
                for (uint16_t v = 0; v < numVerts && pend - p >= 2u; ++v) {
                    uint32_t idx = 0;
                    if (isLwo2 && data[p] == 0xFFu) {
                        if (pend - p < 4u) { p = pend; break; }
                        idx = ByteIO::RdU32BE(data + p) & 0x00FFFFFFu;
                        p += 4u;
                    } else {
                        idx = ByteIO::RdU16BE(data + p);
                        p += 2u;
                    }
                    const uint32_t absIdx = layerVBase + idx;
                    if (absIdx < mesh.vertices.size()) poly.push_back(absIdx);
                }
                emitPoly(poly);

                if (!isLwo2) {
                    if (pend - p < 2u) break;
                    const int16_t surfIdx = ByteIO::RdI16BE(data + p);
                    p += 2u;
                    // LWOB detail polygons: negative surface index is followed by uint16 detailCount + child polygons!
                    if (surfIdx < 0) {
                        if (pend - p < 2u) break;
                        const uint16_t numDetail = ByteIO::RdU16BE(data + p);
                        p += 2u;
                        for (uint16_t d = 0; d < numDetail && pend - p >= 2u; ++d) {
                            const uint16_t dVerts = ByteIO::RdU16BE(data + p) & 0x03FFu;
                            p += 2u;
                            poly.clear();
                            for (uint16_t dv = 0; dv < dVerts && pend - p >= 2u; ++dv) {
                                const uint32_t absIdx = layerVBase + ByteIO::RdU16BE(data + p);
                                p += 2u;
                                if (absIdx < mesh.vertices.size()) poly.push_back(absIdx);
                            }
                            if (pend - p < 2u) break;
                            p += 2u; // detail polygon surface index
                            emitPoly(poly);
                        }
                    }
                }
            }
        }
        pos = pend;
        if ((clen & 1u) != 0u && pos < size) ++pos;
    }

    if (mesh.tris.empty() && !wireSegs.empty() && !mesh.vertices.empty()) {
        Vec3f lo = mesh.vertices[0], hi = lo;
        for (const auto& v : mesh.vertices) {
            lo = { std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z) };
            hi = { std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z) };
        }
        const float rad = std::max({ hi.x - lo.x, hi.y - lo.y, hi.z - lo.z, 1e-3f }) * 0.008f;
        const size_t baseCnt = mesh.vertices.size();
        for (const auto& sg : wireSegs) {
            if (sg.first < baseCnt && sg.second < baseCnt) {
                Vec3f a = mesh.vertices[sg.first], b = mesh.vertices[sg.second];
                MeshBuild3D::EmitEdgeStrut(mesh, a, b, rad);
            }
        }
    }

    if (outLayersSeen) *outLayersSeen = std::max(layersSeen, 1);
    return !mesh.vertices.empty() && !mesh.tris.empty();
}

inline bool ParseLightWaveLwo(const uint8_t* data, size_t size, LoadedMesh3D& mesh) {
    return ParseLightWaveLwoLayer(data, size, mesh, -1);
}

} // namespace Formats
