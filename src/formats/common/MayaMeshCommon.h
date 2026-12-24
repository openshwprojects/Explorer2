#pragma once
// MayaMeshCommon.h — A Maya mesh node (vertices, edges, faces) turned into triangles
// Part of MeshFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailMaya {

struct MayaEdge { int32_t v0 = 0, v1 = 0; };

inline void EmitMayaMeshNode(
    const std::vector<Vec3f>& vt,
    const std::vector<Vec3f>& ptTweaks,
    const std::vector<MayaEdge>& edges,
    const std::vector<std::vector<int32_t>>& faceEdgeLoops,
    const DetailScad::Mat4& xform,
    LoadedMesh3D& mesh)
{
    if (vt.empty() || faceEdgeLoops.empty()) return;
    uint32_t vBase = static_cast<uint32_t>(mesh.vertices.size());
    bool flip = (xform.Det3x3() < 0.0f);
    for (size_t i = 0; i < vt.size(); ++i) {
        Vec3f p = vt[i];
        if (i < ptTweaks.size()) {
            p.x += ptTweaks[i].x;
            p.y += ptTweaks[i].y;
            p.z += ptTweaks[i].z;
        }
        mesh.vertices.push_back(xform.TransformPoint(p));
    }

    for (const auto& eloop : faceEdgeLoops) {
        if (eloop.size() < 3) continue;
        std::vector<uint32_t> ring;
        ring.reserve(eloop.size());
        for (int32_t eref : eloop) {
            int32_t eIdx = (eref >= 0) ? eref : (-eref - 1);
            if (eIdx < 0 || static_cast<size_t>(eIdx) >= edges.size()) continue;
            int32_t vStart = (eref >= 0) ? edges[eIdx].v0 : edges[eIdx].v1;
            if (vStart >= 0 && static_cast<size_t>(vStart) < vt.size()) {
                ring.push_back(vBase + static_cast<uint32_t>(vStart));
            }
        }
        for (size_t k = 1; k + 1 < ring.size(); ++k) {
            if (flip) mesh.tris.push_back({ ring[0], ring[k + 1], ring[k], {} });
            else      mesh.tris.push_back({ ring[0], ring[k], ring[k + 1], {} });
        }
    }
}

} // namespace DetailMaya

} // namespace Formats
