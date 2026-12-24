#pragma once
// IdTech4Md5Common.h — id Tech 4 MD5: the lexer, joints, meshes and skinning
// Part of MeshFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace Md5Detail {

struct Quat4f {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = -1.0f;
};

inline Quat4f BuildMd5Quat(float qx, float qy, float qz) {
    float t = 1.0f - (qx * qx + qy * qy + qz * qz);
    float qw = (t <= 0.0f) ? 0.0f : -std::sqrt(t);
    return { qx, qy, qz, qw };
}

inline Quat4f QuatNormalize(const Quat4f& q) {
    float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (len > 1e-7f) {
        float inv = 1.0f / len;
        return { q.x * inv, q.y * inv, q.z * inv, q.w * inv };
    }
    return { 0.0f, 0.0f, 0.0f, -1.0f };
}

using MeshBuild3D::QuatMul;

using MeshBuild3D::QuatRotate;

// Convert id Tech Z-up right-handed coords to Explorer2 Y-up viewport
inline Vec3f IdTechToViewport(const Vec3f& p) {
    return { p.x, p.z, -p.y };
}

struct Md5Joint {
    std::string name;
    int parent = -1;
    Vec3f pos = {};
    Quat4f orient = {};
};

struct Md5Lexer {
    std::string_view src;
    size_t pos = 0;

    void SkipWsAndComments() {
        while (pos < src.size()) {
            char c = src[pos];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos;
                continue;
            }
            if (c == '/' && pos + 1 < src.size() && src[pos + 1] == '/') {
                pos += 2;
                while (pos < src.size() && src[pos] != '\n') ++pos;
                continue;
            }
            if (c == '/' && pos + 1 < src.size() && src[pos + 1] == '*') {
                pos += 2;
                while (pos + 1 < src.size() && !(src[pos] == '*' && src[pos + 1] == '/')) ++pos;
                if (pos + 1 < src.size()) pos += 2;
                else pos = src.size();
                continue;
            }
            break;
        }
    }

    bool Next(std::string_view& outTok, bool* wasQuoted = nullptr) {
        if (wasQuoted) *wasQuoted = false;
        SkipWsAndComments();
        if (pos >= src.size()) return false;
        char c = src[pos];
        if (c == '"') {
            if (wasQuoted) *wasQuoted = true;
            size_t start = ++pos;
            while (pos < src.size() && src[pos] != '"') ++pos;
            outTok = src.substr(start, pos - start);
            if (pos < src.size() && src[pos] == '"') ++pos;
            return true;
        }
        if (c == '{' || c == '}' || c == '(' || c == ')') {
            outTok = src.substr(pos, 1);
            ++pos;
            return true;
        }
        size_t start = pos;
        while (pos < src.size()) {
            char ch = src[pos];
            if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' ||
                ch == '{' || ch == '}' || ch == '(' || ch == ')' || ch == '"') {
                break;
            }
            if (ch == '/' && pos + 1 < src.size() && (src[pos + 1] == '/' || src[pos + 1] == '*')) {
                break;
            }
            ++pos;
        }
        outTok = src.substr(start, pos - start);
        return !outTok.empty();
    }

    bool Expect(std::string_view lit) {
        std::string_view tok;
        return Next(tok) && tok == lit;
    }

    bool NextInt(int& outVal) {
        std::string_view tok;
        if (!Next(tok) || tok.empty()) return false;
        char buf[64];
        if (tok.size() >= sizeof(buf)) return false;
        std::memcpy(buf, tok.data(), tok.size());
        buf[tok.size()] = '\0';
        char* endPtr = nullptr;
        long v = std::strtol(buf, &endPtr, 10);
        if (endPtr != buf + tok.size()) return false;
        outVal = static_cast<int>(v);
        return true;
    }

    bool NextFloat(float& outVal) {
        std::string_view tok;
        if (!Next(tok) || tok.empty()) return false;
        char buf[64];
        if (tok.size() >= sizeof(buf)) return false;
        std::memcpy(buf, tok.data(), tok.size());
        buf[tok.size()] = '\0';
        char* endPtr = nullptr;
        float v = std::strtof(buf, &endPtr);
        if (endPtr != buf + tok.size() || !std::isfinite(v)) return false;
        outVal = v;
        return true;
    }

    bool NextVec3Paren(Vec3f& v) {
        return Expect("(") && NextFloat(v.x) && NextFloat(v.y) && NextFloat(v.z) && Expect(")");
    }

    bool SkipBalancedBraces() {
        int depth = 1;
        std::string_view tok;
        bool quoted = false;
        while (depth > 0 && Next(tok, &quoted)) {
            if (!quoted) {
                if (tok == "{") ++depth;
                else if (tok == "}") --depth;
            }
        }
        return depth == 0;
    }
};

inline void AppendBoneOctahedron(LoadedMesh3D& mesh, const Vec3f& a, const Vec3f& b, float fallbackRadius) {
    Vec3f d = { b.x - a.x, b.y - a.y, b.z - a.z };
    float len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (len < 1e-5f) {
        MeshBuild3D::EmitOctahedron(mesh, a, std::max(0.05f, fallbackRadius));
        return;
    }
    MeshBuild3D::AppendOctahedralBonePrism(mesh, a, b, 0.11f, fallbackRadius * 0.35f);
}

struct Md5SubMeshRaw {
    struct Vert {
        int startWeight = 0;
        int countWeight = 0;
    };
    struct Weight {
        int joint = 0;
        float bias = 0.0f;
        Vec3f pos = {};
    };
    struct Tri {
        int i0 = 0, i1 = 0, i2 = 0;
    };
    std::vector<Vert> verts;
    std::vector<Weight> weights;
    std::vector<Tri> tris;
};

inline bool ParseMd5MeshRaw(std::string_view sv, std::vector<Md5Joint>& outJoints, std::vector<Md5SubMeshRaw>& outMeshes) {
    Md5Lexer lex{ sv, 0 };
    std::string_view tok;
    if (!lex.Next(tok) || tok != "MD5Version") return false;
    int version = 0;
    if (!lex.NextInt(version) || version != 10) return false;

    int declaredJoints = -1;
    int declaredMeshes = -1;

    while (lex.Next(tok)) {
        if (tok == "commandline") {
            std::string_view dummy;
            if (!lex.Next(dummy)) return false;
        } else if (tok == "numJoints") {
            if (!lex.NextInt(declaredJoints) || declaredJoints <= 0 || declaredJoints > 65536) return false;
        } else if (tok == "numMeshes") {
            if (!lex.NextInt(declaredMeshes) || declaredMeshes <= 0 || declaredMeshes > 16384) return false;
        } else if (tok == "joints") {
            if (!lex.Expect("{")) return false;
            while (lex.Next(tok)) {
                if (tok == "}") break;
                Md5Joint j;
                j.name = std::string(tok);
                Vec3f qxyz = {};
                if (!lex.NextInt(j.parent) || !lex.NextVec3Paren(j.pos) || !lex.NextVec3Paren(qxyz)) {
                    return false;
                }
                if (j.parent >= static_cast<int>(outJoints.size()) || j.parent < -1) return false;
                j.orient = BuildMd5Quat(qxyz.x, qxyz.y, qxyz.z);
                outJoints.push_back(std::move(j));
                if (outJoints.size() > 65536) return false;
            }
        } else if (tok == "mesh") {
            if (!lex.Expect("{")) return false;
            Md5SubMeshRaw sm;
            bool closed = false;
            while (lex.Next(tok)) {
                if (tok == "}") { closed = true; break; }
                if (tok == "shader") {
                    std::string_view sh;
                    if (!lex.Next(sh)) return false;
                } else if (tok == "numverts") {
                    int nv = 0;
                    if (!lex.NextInt(nv) || nv < 0 || nv > 2000000) return false;
                    sm.verts.assign(static_cast<size_t>(nv), {});
                } else if (tok == "vert") {
                    int vIdx = 0, sw = 0, cw = 0;
                    float u = 0.0f, v = 0.0f;
                    if (!lex.NextInt(vIdx) || !lex.Expect("(") || !lex.NextFloat(u) || !lex.NextFloat(v) ||
                        !lex.Expect(")") || !lex.NextInt(sw) || !lex.NextInt(cw)) {
                        return false;
                    }
                    if (vIdx < 0 || static_cast<size_t>(vIdx) >= sm.verts.size() || sw < 0 || cw <= 0) return false;
                    sm.verts[static_cast<size_t>(vIdx)] = { sw, cw };
                } else if (tok == "numtris") {
                    int nt = 0;
                    if (!lex.NextInt(nt) || nt < 0 || nt > 4000000) return false;
                    sm.tris.assign(static_cast<size_t>(nt), {});
                } else if (tok == "tri") {
                    int tIdx = 0, a = 0, b = 0, c = 0;
                    if (!lex.NextInt(tIdx) || !lex.NextInt(a) || !lex.NextInt(b) || !lex.NextInt(c)) return false;
                    if (tIdx < 0 || static_cast<size_t>(tIdx) >= sm.tris.size()) return false;
                    sm.tris[static_cast<size_t>(tIdx)] = { a, b, c };
                } else if (tok == "numweights") {
                    int nw = 0;
                    if (!lex.NextInt(nw) || nw < 0 || nw > 4000000) return false;
                    sm.weights.assign(static_cast<size_t>(nw), {});
                } else if (tok == "weight") {
                    int wIdx = 0, jIdx = 0;
                    float bias = 0.0f;
                    Vec3f wp = {};
                    if (!lex.NextInt(wIdx) || !lex.NextInt(jIdx) || !lex.NextFloat(bias) || !lex.NextVec3Paren(wp)) {
                        return false;
                    }
                    if (wIdx < 0 || static_cast<size_t>(wIdx) >= sm.weights.size()) return false;
                    sm.weights[static_cast<size_t>(wIdx)] = { jIdx, bias, wp };
                }
            }
            if (!closed) return false;
            outMeshes.push_back(std::move(sm));
        }
    }

    if (outJoints.empty() || outMeshes.empty()) return false;
    if (declaredJoints > 0 && static_cast<int>(outJoints.size()) != declaredJoints) return false;
    if (declaredMeshes > 0 && static_cast<int>(outMeshes.size()) != declaredMeshes) return false;
    return true;
}

inline bool SkinMd5SubMeshes(
    const std::vector<Md5Joint>& joints,
    const std::vector<Md5SubMeshRaw>& subMeshes,
    LoadedMesh3D& mesh)
{
    const int nJoints = static_cast<int>(joints.size());
    for (const auto& sm : subMeshes) {
        if (sm.verts.empty() || sm.tris.empty() || sm.weights.empty()) continue;
        const uint32_t baseV = static_cast<uint32_t>(mesh.vertices.size());
        const int nVerts = static_cast<int>(sm.verts.size());
        const int nWeights = static_cast<int>(sm.weights.size());

        for (int vi = 0; vi < nVerts; ++vi) {
            const auto& v = sm.verts[static_cast<size_t>(vi)];
            if (v.countWeight <= 0 || v.startWeight < 0 || v.startWeight + v.countWeight > nWeights) {
                return false;
            }
            Vec3f skinned = { 0.0f, 0.0f, 0.0f };
            for (int k = 0; k < v.countWeight; ++k) {
                const auto& w = sm.weights[static_cast<size_t>(v.startWeight + k)];
                if (w.joint < 0 || w.joint >= nJoints) return false;
                const auto& jnt = joints[static_cast<size_t>(w.joint)];
                Vec3f rotPos = QuatRotate(jnt.orient, w.pos);
                skinned.x += (jnt.pos.x + rotPos.x) * w.bias;
                skinned.y += (jnt.pos.y + rotPos.y) * w.bias;
                skinned.z += (jnt.pos.z + rotPos.z) * w.bias;
            }
            mesh.vertices.push_back(IdTechToViewport(skinned));
        }

        for (const auto& t : sm.tris) {
            if (t.i0 < 0 || t.i0 >= nVerts || t.i1 < 0 || t.i1 >= nVerts || t.i2 < 0 || t.i2 >= nVerts) {
                return false;
            }
            // Doom 3 MD5 triangles use clockwise front-face winding in Z-up space; flip (i0, i2, i1) for CCW
            mesh.tris.push_back({
                baseV + static_cast<uint32_t>(t.i0),
                baseV + static_cast<uint32_t>(t.i2),
                baseV + static_cast<uint32_t>(t.i1),
                {}
            });
        }
    }
    return !mesh.vertices.empty() && !mesh.tris.empty();
}

} // namespace Md5Detail

} // namespace Formats
