#pragma once
// ValveSmd.h — Valve Studiomdl Data (.smd) Source Engine Reference Mesh & Skeletal Animation Parser

namespace Formats {

inline bool ParseValveSmdMesh(std::string_view sv, LoadedMesh3D& mesh) {
    if (sv.size() < 12) return false;
    const size_t nulScan = std::min<size_t>(sv.size(), 8192u);
    for (size_t i = 0; i < nulScan; ++i) {
        if (sv[i] == '\0') return false;
    }
    sv = ReaderText::StripUtf8Bom(sv);

    if (sv.find("version") == std::string_view::npos &&
        sv.find("triangles") == std::string_view::npos &&
        sv.find("nodes") == std::string_view::npos)
    {
        return false;
    }

    mesh.vertices.clear();
    mesh.tris.clear();
    mesh.formatName = L"Valve Studiomdl Data (.smd)";

    struct SmdBone {
        int parent = -1;
        bool present = false;
        float lx = 0, ly = 0, lz = 0;
        float rx = 0, ry = 0, rz = 0;
        bool posed = false;
    };
    std::unordered_map<int, SmdBone> bones;
    size_t timeBlockCount = 0;
    bool readingFrame0 = false;

    enum class Sec { None, Nodes, Skeleton, Triangles };
    Sec sec = Sec::None;
    std::vector<Vec3f> triVerts;

    size_t pos = 0;
    while (pos < sv.size() && mesh.tris.size() < 500000u) {
        std::string_view ln;
        if (!ReaderText::NextLineSv(sv, pos, ln)) break;
        const size_t cmt = ln.find("//");
        if (cmt != std::string_view::npos) ln = ln.substr(0, cmt);
        ln = ReaderText::TrimCrTabSpace(ln);
        if (ln.empty()) continue;

        if (sec == Sec::None) {
            if (ln == "nodes") sec = Sec::Nodes;
            else if (ln == "skeleton") sec = Sec::Skeleton;
            else if (ln == "triangles") { sec = Sec::Triangles; triVerts.clear(); }
            continue;
        }

        if (ln == "end") {
            sec = Sec::None;
            readingFrame0 = false;
            triVerts.clear();
            continue;
        }

        if (sec == Sec::Nodes) {
            // `<id> "<name>" <parentId>`
            std::string_view idTok;
            int id = -1;
            if (!ReaderText::NextTokenSv(ln, idTok) || !ReaderText::ParseIntSv(idTok, id) || id < 0 || id > 4096) continue;
            const size_t q2 = ln.rfind('"');
            std::string_view afterName = (q2 != std::string_view::npos && q2 + 1 < ln.size()) ? ln.substr(q2 + 1) : ln;
            std::string_view parTok;
            int parentId = -1;
            if (ReaderText::NextTokenSv(afterName, parTok) && ReaderText::ParseIntSv(parTok, parentId)) {
                bones[id].parent = parentId;
                bones[id].present = true;
            }
        } else if (sec == Sec::Skeleton) {
            if (ln.rfind("time", 0) == 0 && (ln.size() == 4u || ln[4] == ' ' || ln[4] == '\t')) {
                readingFrame0 = (timeBlockCount == 0u);
                ++timeBlockCount;
                continue;
            }
            if (readingFrame0) {
                std::string_view tId, tx, ty, tz, trx, try_, trz;
                int id = -1;
                float x = 0, y = 0, z = 0, rx = 0, ry = 0, rz = 0;
                if (ReaderText::NextTokenSv(ln, tId) && ReaderText::ParseIntSv(tId, id) &&
                    ReaderText::NextTokenSv(ln, tx)  && ReaderText::ParseFloatSv(tx, x) &&
                    ReaderText::NextTokenSv(ln, ty)  && ReaderText::ParseFloatSv(ty, y) &&
                    ReaderText::NextTokenSv(ln, tz)  && ReaderText::ParseFloatSv(tz, z) &&
                    ReaderText::NextTokenSv(ln, trx) && ReaderText::ParseFloatSv(trx, rx) &&
                    ReaderText::NextTokenSv(ln, try_)&& ReaderText::ParseFloatSv(try_, ry) &&
                    ReaderText::NextTokenSv(ln, trz) && ReaderText::ParseFloatSv(trz, rz))
                {
                    auto& b = bones[id];
                    b.present = true;
                    b.lx = x; b.ly = y; b.lz = z;
                    b.rx = rx; b.ry = ry; b.rz = rz;
                    b.posed = true;
                }
            }
        } else if (sec == Sec::Triangles) {
            // Vertex line starts with bone integer ID: `<bone> <x> <y> <z> <nx> <ny> <nz> <u> <v> ...`
            std::string_view rest = ln;
            std::string_view tb, tx, ty, tz;
            int bone = 0;
            float x = 0.0f, y = 0.0f, z = 0.0f;
            if (ReaderText::NextTokenSv(rest, tb) && ReaderText::ParseIntSv(tb, bone) &&
                ReaderText::NextTokenSv(rest, tx) && ReaderText::ParseFloatSv(tx, x) &&
                ReaderText::NextTokenSv(rest, ty) && ReaderText::ParseFloatSv(ty, y) &&
                ReaderText::NextTokenSv(rest, tz) && ReaderText::ParseFloatSv(tz, z))
            {
                triVerts.push_back({ x, z, -y }); // Source Z-up -> Studio Y-up
                if (triVerts.size() == 3u) {
                    const uint32_t b = static_cast<uint32_t>(mesh.vertices.size());
                    mesh.vertices.push_back(triVerts[0]);
                    mesh.vertices.push_back(triVerts[1]);
                    mesh.vertices.push_back(triVerts[2]);
                    mesh.tris.push_back({ b, b + 1u, b + 2u, {} });
                    triVerts.clear();
                }
            } else {
                // Material name line resets current triangle accumulator
                triVerts.clear();
            }
        }
    }

    if (timeBlockCount > 0u) {
        mesh.animFrameCount = timeBlockCount;
    }

    // Fallback for skeletal animation / rig-only .smd files (nodes + skeleton without triangles)
    if (mesh.tris.empty() && !bones.empty()) {
        auto makeLocalMat = [](const SmdBone& b, float m[16]) {
            const float cx = std::cos(b.rx), sx = std::sin(b.rx);
            const float cy = std::cos(b.ry), sy = std::sin(b.ry);
            const float cz = std::cos(b.rz), sz = std::sin(b.rz);
            // Valve SMD intrinsic XYZ / extrinsic Z*Y*X rotation + translation
            m[0] = cy * cz;  m[1] = cz * sx * sy - cx * sz;  m[2]  = cx * cz * sy + sx * sz;  m[3]  = b.lx;
            m[4] = cy * sz;  m[5] = cx * cz + sx * sy * sz;  m[6]  = -cz * sx + cx * sy * sz; m[7]  = b.ly;
            m[8] = -sy;      m[9] = cy * sx;                 m[10] = cx * cy;                 m[11] = b.lz;
            m[12] = 0.0f;    m[13] = 0.0f;                   m[14] = 0.0f;                    m[15] = 1.0f;
        };

        std::unordered_map<int, std::array<float, 16>> worldMats;
        auto evalWorld = [&](auto& self, int id, int depth) -> const std::array<float, 16>* {
            auto wIt = worldMats.find(id);
            if (wIt != worldMats.end()) return &wIt->second;
            auto bIt = bones.find(id);
            if (bIt == bones.end() || !bIt->second.present || depth > 64) return nullptr;

            std::array<float, 16> loc{};
            makeLocalMat(bIt->second, loc.data());
            if (bIt->second.parent >= 0 && bIt->second.parent != id) {
                if (const auto* pm = self(self, bIt->second.parent, depth + 1)) {
                    std::array<float, 16> prod{};
                    MeshBuild3D::MatMul4RowMajor(pm->data(), loc.data(), prod.data());
                    worldMats[id] = prod;
                    return &worldMats[id];
                }
            }
            worldMats[id] = loc;
            return &worldMats[id];
        };

        for (const auto& [id, b] : bones) {
            if (!b.posed) continue;
            const auto* curM = evalWorld(evalWorld, id, 0);
            if (!curM) continue;
            const Vec3f childPos = { (*curM)[3], (*curM)[11], -(*curM)[7] };
            if (b.parent >= 0 && b.parent != id) {
                if (const auto* parM = evalWorld(evalWorld, b.parent, 0)) {
                    const Vec3f parPos = { (*parM)[3], (*parM)[11], -(*parM)[7] };
                    MeshBuild3D::AppendOctahedralBonePrism(mesh, parPos, childPos, 0.12f, 0.02f);
                }
            }
        }
        if (!mesh.tris.empty()) {
            mesh.formatName = L"Valve Studiomdl Skeleton (.smd)";
        }
    }

    return !mesh.vertices.empty() && !mesh.tris.empty();
}

} // namespace Formats
