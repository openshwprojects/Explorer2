#pragma once
// Cal3DSkeletonCommon.h — Cal3D skeletons, skinning and bone shapes (the CryEngine reader uses them too)
// Part of MeshFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace CalCryDetail {

// little-endian loads (ByteIO.h)
inline uint16_t RdU16(const uint8_t* p) { return ::Explorer2::ByteIO::RdU16LE(p); }
inline uint32_t RdU32(const uint8_t* p) { return ::Explorer2::ByteIO::RdU32LE(p); }
inline int32_t RdI32(const uint8_t* p) { return ::Explorer2::ByteIO::RdI32LE(p); }
inline float RdF32(const uint8_t* p) { return ::Explorer2::ByteIO::RdF32LE(p); }

using ::Explorer2::ByteIO::HalfToFloat;

struct Quat {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;
    static Quat Normalize(Quat q) {
        float n2 = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
        if (!std::isfinite(n2) || n2 < 1e-12f) return { 0.0f, 0.0f, 0.0f, 1.0f };
        float inv = 1.0f / std::sqrt(n2);
        return { q.x * inv, q.y * inv, q.z * inv, q.w * inv };
    }
    static Quat Mul(const Quat& a, const Quat& b) { return MeshBuild3D::QuatMul(a, b); }
    Vec3f Rotate(const Vec3f& v) const {
        // v + 2*w*(q.xyz x v) + 2*(q.xyz x (q.xyz x v))
        float tx = 2.0f * (y * v.z - z * v.y);
        float ty = 2.0f * (z * v.x - x * v.z);
        float tz = 2.0f * (x * v.y - y * v.x);
        return {
            v.x + w * tx + (y * tz - z * ty),
            v.y + w * ty + (z * tx - x * tz),
            v.z + w * tz + (x * ty - y * tx)
        };
    }
};

struct CalBone {
    std::string name;
    int32_t parentId = -1;
    Vec3f localPos = { 0.0f, 0.0f, 0.0f };
    Quat  localRot = { 0.0f, 0.0f, 0.0f, 1.0f };
    Vec3f bindSpacePos = { 0.0f, 0.0f, 0.0f }; // Cal3D localSpaceTranslation (model -> bone bind)
    Quat  bindSpaceRot = { 0.0f, 0.0f, 0.0f, 1.0f };
    Vec3f worldPos = { 0.0f, 0.0f, 0.0f };
    Quat  worldRot = { 0.0f, 0.0f, 0.0f, 1.0f };
};

inline void EvaluateCalSkeletonWorld(std::vector<CalBone>& bones) {
    std::vector<uint8_t> state(bones.size(), 0);
    std::function<void(size_t, int)> eval = [&](size_t idx, int depth) {
        if (state[idx] == 2) return;
        if (state[idx] == 1 || depth > 256) {
            bones[idx].worldPos = bones[idx].localPos;
            bones[idx].worldRot = Quat::Normalize(bones[idx].localRot);
            state[idx] = 2;
            return;
        }
        state[idx] = 1;
        CalBone& b = bones[idx];
        Quat lr = Quat::Normalize(b.localRot);
        if (b.parentId >= 0 && static_cast<size_t>(b.parentId) < bones.size()) {
            size_t pIdx = static_cast<size_t>(b.parentId);
            eval(pIdx, depth + 1);
            b.worldRot = Quat::Normalize(Quat::Mul(bones[pIdx].worldRot, lr));
            Vec3f rp = bones[pIdx].worldRot.Rotate(b.localPos);
            b.worldPos = { bones[pIdx].worldPos.x + rp.x, bones[pIdx].worldPos.y + rp.y, bones[pIdx].worldPos.z + rp.z };
        } else {
            b.worldRot = lr;
            b.worldPos = b.localPos;
        }
        state[idx] = 2;
    };
    for (size_t i = 0; i < bones.size(); ++i) eval(i, 0);
}

inline bool ParseCal3DBinarySkeleton(const uint8_t* data, size_t size, std::vector<CalBone>& outBones) {
    outBones.clear();
    if (!data || size < 16 || std::memcmp(data, "CSF\0", 4) != 0) return false;
    int32_t ver = RdI32(data + 4);
    int32_t numBones = RdI32(data + 8);
    if (ver < 700 || ver > 1500 || numBones <= 0 || numBones > 8192) return false;

    size_t pos = 12;
    outBones.reserve(static_cast<size_t>(numBones));
    for (int32_t i = 0; i < numBones; ++i) {
        if (pos + 4 > size) return false;
        int32_t nameLen = RdI32(data + pos); pos += 4;
        if (nameLen <= 0 || nameLen > 1024 || pos + static_cast<size_t>(nameLen) > size) return false;
        CalBone b;
        b.name.assign(reinterpret_cast<const char*>(data + pos), static_cast<size_t>(nameLen));
        while (!b.name.empty() && b.name.back() == '\0') b.name.pop_back();
        pos += static_cast<size_t>(nameLen);

        // 14 floats (translation[3], rotation[4], localSpaceTranslation[3], localSpaceRotation[4]) + parentId (4B)
        size_t fixedBytes = 14u * 4u + 4u + ((ver < 900) ? 12u : 0u) + 4u;
        if (pos + fixedBytes > size) return false;

        b.localPos = { RdF32(data + pos + 0), RdF32(data + pos + 4), RdF32(data + pos + 8) };
        b.localRot = { RdF32(data + pos + 12), RdF32(data + pos + 16), RdF32(data + pos + 20), RdF32(data + pos + 24) };
        b.bindSpacePos = { RdF32(data + pos + 28), RdF32(data + pos + 32), RdF32(data + pos + 36) };
        b.bindSpaceRot = { RdF32(data + pos + 40), RdF32(data + pos + 44), RdF32(data + pos + 48), RdF32(data + pos + 52) };
        b.parentId = RdI32(data + pos + 56);
        pos += 60;
        if (ver < 900) pos += 12; // legacy lighting RGB floats

        int32_t numChildren = RdI32(data + pos); pos += 4;
        if (numChildren < 0 || numChildren > 8192 || pos + static_cast<size_t>(numChildren) * 4u > size) return false;
        pos += static_cast<size_t>(numChildren) * 4u;

        if (!std::isfinite(b.localPos.x) || !std::isfinite(b.localPos.y) || !std::isfinite(b.localPos.z) ||
            !std::isfinite(b.bindSpacePos.x) || !std::isfinite(b.bindSpacePos.y) || !std::isfinite(b.bindSpacePos.z)) {
            return false;
        }
        outBones.push_back(std::move(b));
    }
    EvaluateCalSkeletonWorld(outBones);
    return !outBones.empty();
}

struct CalWeightedVert {
    Vec3f pos = {};
    std::vector<std::pair<int32_t, float>> infs;
};

inline void ApplyCal3DSkinning(
    const std::vector<CalBone>& bones,
    std::vector<CalWeightedVert>& verts,
    std::vector<Vec3f>& outPositions)
{
    outPositions.resize(verts.size());
    if (bones.empty()) {
        for (size_t i = 0; i < verts.size(); ++i) outPositions[i] = verts[i].pos;
        return;
    }
    for (size_t i = 0; i < verts.size(); ++i) {
        const auto& wv = verts[i];
        Vec3f accum = { 0.0f, 0.0f, 0.0f };
        float wSum = 0.0f;
        for (const auto& [bId, w] : wv.infs) {
            if (bId >= 0 && static_cast<size_t>(bId) < bones.size() && std::isfinite(w) && w > 1e-6f) {
                const CalBone& b = bones[static_cast<size_t>(bId)];
                // Cal3D skinning equation: v_bone = bindSpaceRot * v_mesh + bindSpacePos; v_world = worldRot * v_bone + worldPos
                Quat br = Quat::Normalize(b.bindSpaceRot);
                Vec3f vb = br.Rotate(wv.pos);
                vb.x += b.bindSpacePos.x; vb.y += b.bindSpacePos.y; vb.z += b.bindSpacePos.z;
                Vec3f vw = b.worldRot.Rotate(vb);
                vw.x += b.worldPos.x; vw.y += b.worldPos.y; vw.z += b.worldPos.z;
                accum.x += vw.x * w;
                accum.y += vw.y * w;
                accum.z += vw.z * w;
                wSum += w;
            }
        }
        if (wSum > 1e-6f) {
            float invW = 1.0f / wSum;
            outPositions[i] = { accum.x * invW, accum.y * invW, accum.z * invW };
        } else {
            outPositions[i] = wv.pos;
        }
    }
}

inline void LoadCompanionCalSkeleton(const std::wstring& fullPath, std::vector<CalBone>& outBones) {
    outBones.clear();
    if (fullPath.empty()) return;
    std::wstring dir = PathUtils::GetParentPath(fullPath);
    std::wstring stem = PathUtils::GetStem(PathUtils::GetFileName(fullPath), false);
    std::vector<uint8_t> csfBytes;
    if (PathUtils::ReadFileBytes(dir + L"\\" + stem + L".csf", 16 * 1024 * 1024, csfBytes) && !csfBytes.empty()) {
        if (ParseCal3DBinarySkeleton(csfBytes.data(), csfBytes.size(), outBones)) return;
    }
    // Also check if a single .csf skeleton shares the directory (standard Cal3D character folder layout)
    WIN32_FIND_DATAW fd = {};
    HANDLE hFind = FindFirstFileW((dir + L"\\*.csf").c_str(), &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        std::wstring foundCsf;
        int count = 0;
        do {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                foundCsf = dir + L"\\" + fd.cFileName;
                ++count;
            }
        } while (FindNextFileW(hFind, &fd) && count <= 2);
        FindClose(hFind);
        if (count == 1) {
            csfBytes.clear();
            if (PathUtils::ReadFileBytes(foundCsf, 16 * 1024 * 1024, csfBytes) && !csfBytes.empty()) {
                ParseCal3DBinarySkeleton(csfBytes.data(), csfBytes.size(), outBones);
            }
        }
    }
}

inline void AppendOctahedralBonePrism(
    const Vec3f& a,
    const Vec3f& b,
    std::vector<Vec3f>& verts,
    std::vector<MeshTriangle>& tris)
{
    MeshBuild3D::AppendOctahedralBonePrism(verts, tris, a, b, 0.10f, 1e-4f);
}

inline void ParseXmlFloatsSimple(std::string_view sv, std::vector<float>& out) {
    const char* p = sv.data();
    const char* end = p + sv.size();
    while (p < end) {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',')) ++p;
        if (p >= end) break;
        if (*p == '+') ++p;
        float v = 0.0f;
        auto r = std::from_chars(p, end, v);
        if (r.ec != std::errc{} || r.ptr == p) {
            while (p < end && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && *p != ',') ++p;
            continue;
        }
        p = r.ptr;
        if (std::isfinite(v)) out.push_back(v);
    }
}

inline std::string_view ExtractXmlAttr(std::string_view tag, std::string_view attrName) { // names in any case
    std::string_view v;
    return ::Explorer2::XmlTagScan::FindAttr(tag, attrName, v, true, /*ignoreCase=*/true) ? v : std::string_view();
}

} // namespace CalCryDetail

} // namespace Formats
