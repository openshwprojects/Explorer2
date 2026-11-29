#pragma once
// BvhMocap.h — Biovision Hierarchy Motion Capture Skeleton (.bvh) 3D Bone Mesh Parser

namespace Formats {

inline bool ParseBvhSkeletonMesh(std::string_view sv, LoadedMesh3D& mesh) {
    if (sv.size() < 16) return false;
    const size_t nulScan = std::min<size_t>(sv.size(), 8192u);
    for (size_t i = 0; i < nulScan; ++i) {
        if (sv[i] == '\0') return false;
    }
    sv = ReaderText::StripUtf8Bom(sv);
    if (sv.find("HIERARCHY") == std::string_view::npos && sv.find("OFFSET") == std::string_view::npos) return false;

    mesh.vertices.clear();
    mesh.tris.clear();
    mesh.formatName = L"Biovision Hierarchy Motion Capture (.bvh)";

    std::vector<Vec3f> stack;
    stack.push_back({ 0.0f, 0.0f, 0.0f });

    struct BoneSeg { Vec3f a; Vec3f b; };
    std::vector<BoneSeg> bones;

    bool inMotion = false;
    size_t pos = 0;
    while (pos < sv.size() && bones.size() < 8000u) {
        std::string_view ln;
        if (!ReaderText::NextLineSv(sv, pos, ln)) break;
        ln = ReaderText::TrimCrTabSpace(ln);
        if (ln.empty()) continue;

        if (!inMotion) {
            if (ln.rfind("MOTION", 0) == 0) {
                inMotion = true;
                continue;
            }
            if (ln.find('{') != std::string_view::npos) {
                if (stack.size() < 256u) stack.push_back(stack.back());
            }
            if (ln.rfind("OFFSET", 0) == 0) {
                std::string_view rest = ln.substr(6);
                std::string_view tx, ty, tz;
                float ox = 0.0f, oy = 0.0f, oz = 0.0f;
                if (ReaderText::NextTokenSv(rest, tx) && ReaderText::ParseFloatSv(tx, ox) &&
                    ReaderText::NextTokenSv(rest, ty) && ReaderText::ParseFloatSv(ty, oy) &&
                    ReaderText::NextTokenSv(rest, tz) && ReaderText::ParseFloatSv(tz, oz))
                {
                    const Vec3f parent = (stack.size() >= 2u) ? stack[stack.size() - 2u] : Vec3f{ 0, 0, 0 };
                    const Vec3f cur = { parent.x + ox, parent.y + oy, parent.z + oz };
                    stack.back() = cur;
                    // ROOT's OFFSET places the skeleton root; bones connect parent joints to child/End Site joints
                    if (stack.size() > 2u && (ox * ox + oy * oy + oz * oz) > 1e-6f) {
                        bones.push_back({ parent, cur });
                    }
                }
            }
            if (ln.find('}') != std::string_view::npos) {
                if (stack.size() > 1u) stack.pop_back();
            }
        } else {
            if (ReaderText::StartsWithCI(ln, "Frames:")) {
                std::string_view fRest = ln.substr(7);
                std::string_view fTok;
                uint64_t frames = 0;
                if (ReaderText::NextTokenSv(fRest, fTok) && ReaderText::ParseUint64Sv(fTok, frames) &&
                    frames > 0 && frames <= 10000000ULL)
                {
                    mesh.animFrameCount = static_cast<size_t>(frames);
                }
                break;
            }
        }
    }

    if (bones.empty()) return false;

    for (const auto& b : bones) {
        MeshBuild3D::AppendOctahedralBonePrism(mesh, b.a, b.b, 0.12f, 0.02f);
    }
    return !mesh.tris.empty();
}

} // namespace Formats
