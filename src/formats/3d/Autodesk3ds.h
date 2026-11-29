#pragma once
#include "../common/MeshBuild3D.h"
// Autodesk3ds.h — Autodesk 3D Studio (.3ds) mesh & KFDATA node-transform reader.

namespace Formats {

inline bool Parse3dsFile(const std::wstring& ext, const std::vector<uint8_t>& buf, uint64_t fileSize, LoadedMesh3D& mesh,
                 uint64_t generation, const std::atomic<uint64_t>* activeGen) {
    using MeshBuild3D::FinalizeMeshBoundsAndNormals;
    (void)fileSize; (void)generation; (void)activeGen;
    if (ext != L".3ds" || buf.size() < 16) return false;
    if (ByteIO::RdU16LE(buf.data()) != 0x4D4Du) return false;

    struct ObjRange3ds {
        std::string name;
        size_t vBegin = 0;
        size_t vEnd   = 0;
        bool hasLocalMat = false;
        float localMat[12] = { 1,0,0, 0,1,0, 0,0,1, 0,0,0 }; // X0..X2, Y0..Y2, Z0..Z2, O0..O2
    };
    struct KfNode3ds {
        std::string objName;
        int16_t nodeId   = -1;
        int16_t parentId = -1;
        Vec3f pivot      = {};
        Vec3f pos        = {};
        bool hasPos      = false;
    };

    mesh.vertices.clear();
    mesh.tris.clear();
    mesh.formatName = L"Autodesk 3D Studio (.3ds)";

    std::vector<Vec3f> rawZUpVerts;
    std::vector<ObjRange3ds> objects;
    std::vector<KfNode3ds> kfNodes;
    uint32_t curBaseVert = 0;

    size_t pos = 6u;
    while (pos + 6u <= buf.size()) {
        const uint16_t cid  = ByteIO::RdU16LE(buf.data() + pos);
        const uint32_t clen = ByteIO::RdU32LE(buf.data() + pos + 2u);
        if (clen < 6u || clen > buf.size() - pos) break; // 32-bit overflow-safe
        const size_t chunkEnd = pos + static_cast<size_t>(clen);

        if (cid == 0x3D3Du || cid == 0x4100u || cid == 0xB000u) {
            pos += 6u;
        } else if (cid == 0xB008u && clen >= 14u) { // KFSEG (startFrame, endFrame)
            const uint32_t startF = ByteIO::RdU32LE(buf.data() + pos + 6u);
            const uint32_t endF   = ByteIO::RdU32LE(buf.data() + pos + 10u);
            if (endF >= startF && (endF - startF + 1u) <= 1000000u) {
                mesh.animFrameCount = std::max<size_t>(mesh.animFrameCount, static_cast<size_t>(endF - startF + 1u));
            }
            pos = chunkEnd;
        } else if (cid == 0xB002u) { // OBJECT_NODE_TAG inside KFDATA
            KfNode3ds node;
            size_t sub = pos + 6u;
            while (sub + 6u <= chunkEnd) {
                const uint16_t scid = ByteIO::RdU16LE(buf.data() + sub);
                const uint32_t sclen = ByteIO::RdU32LE(buf.data() + sub + 2u);
                if (sclen < 6u || sclen > chunkEnd - sub) break;
                const size_t sEnd = sub + static_cast<size_t>(sclen);
                if (scid == 0xB010u) { // NODE_HDR: name\0 + flags1(2) + flags2(2) + parentId(2)
                    size_t np = sub + 6u;
                    while (np < sEnd && buf[np] != 0u) {
                        node.objName.push_back(static_cast<char>(buf[np++]));
                    }
                    if (np + 7u <= sEnd) {
                        node.parentId = ByteIO::RdI16LE(buf.data() + np + 5u);
                    }
                } else if (scid == 0xB030u && sclen >= 8u) { // NODE_ID
                    node.nodeId = ByteIO::RdI16LE(buf.data() + sub + 6u);
                } else if (scid == 0xB013u && sclen >= 18u) { // PIVOT
                    node.pivot = {
                        ByteIO::RdFiniteF32LE(buf.data() + sub + 6u),
                        ByteIO::RdFiniteF32LE(buf.data() + sub + 10u),
                        ByteIO::RdFiniteF32LE(buf.data() + sub + 14u)
                    };
                } else if (scid == 0xB020u && sclen >= 32u) { // POS_TRACK_TAG (flags(2)+unk(8)+nkeys(4)+frame(4)+spline(2)+xyz(12))
                    const uint32_t nKeys = ByteIO::RdU32LE(buf.data() + sub + 16u);
                    if (nKeys > 0u) {
                        const uint16_t spFlags = ByteIO::RdU16LE(buf.data() + sub + 24u);
                        size_t extra = 0u;
                        for (int b = 0; b < 5; ++b) if ((spFlags >> b) & 1u) extra += 4u;
                        if (sub + 26u + extra + 12u <= sEnd) {
                            const size_t po = sub + 26u + extra;
                            node.pos = {
                                ByteIO::RdFiniteF32LE(buf.data() + po + 0u),
                                ByteIO::RdFiniteF32LE(buf.data() + po + 4u),
                                ByteIO::RdFiniteF32LE(buf.data() + po + 8u)
                            };
                            node.hasPos = true;
                        }
                    }
                }
                sub = sEnd;
            }
            if (!node.objName.empty() && node.objName != "$$$DUMMY") {
                kfNodes.push_back(std::move(node));
            }
            pos = chunkEnd;
        } else if (cid == 0x4000u) { // NAMED_OBJECT
            std::string objName;
            size_t p = pos + 6u;
            while (p < chunkEnd && buf[p] != 0u) {
                objName.push_back(static_cast<char>(buf[p++]));
            }
            if (p < chunkEnd) ++p;
            ObjRange3ds r;
            r.name = std::move(objName);
            r.vBegin = rawZUpVerts.size();
            r.vEnd = r.vBegin;
            objects.push_back(std::move(r));
            pos = p;
        } else if (cid == 0x4110u && clen >= 8u) { // TRI_VERTEXL
            const uint16_t nVerts = ByteIO::RdU16LE(buf.data() + pos + 6u);
            curBaseVert = static_cast<uint32_t>(rawZUpVerts.size());
            size_t vp = pos + 8u;
            for (uint16_t v = 0; v < nVerts && vp + 12u <= chunkEnd; ++v, vp += 12u) {
                const float x = ByteIO::RdF32LE(buf.data() + vp + 0u);
                const float y = ByteIO::RdF32LE(buf.data() + vp + 4u);
                const float z = ByteIO::RdF32LE(buf.data() + vp + 8u);
                if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
                    mesh.vertices.clear();
                    mesh.tris.clear();
                    return false;
                }
                rawZUpVerts.push_back({ x, y, z });
            }
            if (!objects.empty()) objects.back().vEnd = rawZUpVerts.size();
            pos = chunkEnd;
        } else if (cid == 0x4160u && clen >= 54u) { // TRI_LOCAL (4x3 local axis + origin matrix)
            if (!objects.empty()) {
                bool okMat = true;
                for (int k = 0; k < 12; ++k) {
                    const float mv = ByteIO::RdF32LE(buf.data() + pos + 6u + static_cast<size_t>(k) * 4u);
                    if (!std::isfinite(mv)) { okMat = false; break; }
                    objects.back().localMat[k] = mv;
                }
                objects.back().hasLocalMat = okMat;
            }
            pos = chunkEnd;
        } else if (cid == 0x4120u && clen >= 8u) { // TRI_FACEL1
            const uint16_t nFaces = ByteIO::RdU16LE(buf.data() + pos + 6u);
            size_t fp = pos + 8u;
            for (uint16_t f = 0; f < nFaces && fp + 8u <= chunkEnd; ++f, fp += 8u) {
                const uint32_t i0 = curBaseVert + ByteIO::RdU16LE(buf.data() + fp + 0u);
                const uint32_t i1 = curBaseVert + ByteIO::RdU16LE(buf.data() + fp + 2u);
                const uint32_t i2 = curBaseVert + ByteIO::RdU16LE(buf.data() + fp + 4u);
                if (i0 < rawZUpVerts.size() && i1 < rawZUpVerts.size() && i2 < rawZUpVerts.size() &&
                    i0 != i1 && i1 != i2 && i0 != i2)
                {
                    mesh.tris.push_back({ i0, i1, i2, {} });
                }
            }
            pos = chunkEnd;
        } else {
            pos = chunkEnd;
        }
    }

    if (rawZUpVerts.empty() || mesh.tris.empty()) {
        mesh.vertices.clear();
        mesh.tris.clear();
        return false;
    }

    // Apply KFDATA node world offsets when present for named objects
    if (!kfNodes.empty() && !objects.empty()) {
        auto resolveWorldPos = [&](const KfNode3ds& startNode) -> Vec3f {
            Vec3f acc = startNode.pos;
            int16_t pid = startNode.parentId;
            for (int depth = 0; depth < 32 && pid >= 0; ++depth) {
                bool found = false;
                for (const auto& cand : kfNodes) {
                    if (cand.nodeId == pid) {
                        acc.x += cand.pos.x; acc.y += cand.pos.y; acc.z += cand.pos.z;
                        pid = cand.parentId;
                        found = true;
                        break;
                    }
                }
                if (!found) break;
            }
            return acc;
        };

        for (const auto& obj : objects) {
            if (obj.vBegin >= obj.vEnd) continue;
            for (const auto& kn : kfNodes) {
                if (kn.hasPos && ReaderText::AsciiEqCI(kn.objName, obj.name)) {
                    const Vec3f worldPos = resolveWorldPos(kn);
                    const float ox = obj.hasLocalMat ? obj.localMat[9]  : 0.0f;
                    const float oy = obj.hasLocalMat ? obj.localMat[10] : 0.0f;
                    const float oz = obj.hasLocalMat ? obj.localMat[11] : 0.0f;
                    for (size_t vi = obj.vBegin; vi < obj.vEnd; ++vi) {
                        rawZUpVerts[vi].x = (rawZUpVerts[vi].x - ox - kn.pivot.x) + worldPos.x;
                        rawZUpVerts[vi].y = (rawZUpVerts[vi].y - oy - kn.pivot.y) + worldPos.y;
                        rawZUpVerts[vi].z = (rawZUpVerts[vi].z - oz - kn.pivot.z) + worldPos.z;
                    }
                    break;
                }
            }
        }
    }

    mesh.vertices.reserve(rawZUpVerts.size());
    for (const auto& v : rawZUpVerts) {
        mesh.vertices.push_back({ v.x, v.z, -v.y }); // 3DS Z-up -> Studio Y-up
    }

    FinalizeMeshBoundsAndNormals(mesh);
    return mesh.loadedOk;
}

} // namespace Formats
