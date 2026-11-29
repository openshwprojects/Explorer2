#pragma once
// RenderWareAsciiRwx.h — Criterion RenderWare 2.x ASCII Script (.rwx) 3D Model Reader

namespace Formats {

inline bool ParseRenderWareAsciiRwx(const uint8_t* data, size_t size, LoadedMesh3D& outMesh) {
    if (!data || size < 16u) return false;
    std::string_view sv(reinterpret_cast<const char*>(data), size);
    if (sv.find('\0') != std::string_view::npos) return false;
    sv = ReaderText::StripUtf8Bom(sv);

    auto makeIdent = []() {
        std::array<float, 16> m{};
        m[0] = m[5] = m[10] = m[15] = 1.0f;
        return m;
    };

    std::vector<std::array<float, 16>> ctmStack = { makeIdent() };
    std::vector<std::array<float, 16>> clumpSaved;
    std::vector<size_t> clumpVertBase = { 0u };
    bool sawRwKeyword = false;

    auto xfPoint = [](const std::array<float, 16>& m, float x, float y, float z) -> Vec3f {
        // RenderWare row-vector convention: [x y z 1] * M
        return {
            x * m[0] + y * m[4] + z * m[8]  + m[12],
            x * m[1] + y * m[5] + z * m[9]  + m[13],
            x * m[2] + y * m[6] + z * m[10] + m[14]
        };
    };

    size_t pos = 0u;
    std::string_view rawLine;
    while (ReaderText::NextLineSv(sv, pos, rawLine)) {
        // Strip '#' comment
        const size_t hashPos = rawLine.find('#');
        if (hashPos != std::string_view::npos) rawLine = rawLine.substr(0, hashPos);
        std::string_view ln = ReaderText::TrimSv(rawLine);
        if (ln.empty()) continue;

        std::string_view cmd;
        if (!ReaderText::NextTokenSv(ln, cmd)) continue;

        if (ReaderText::AsciiEqCI(cmd, "ModelBegin") || ReaderText::AsciiEqCI(cmd, "ProtoBegin")) {
            sawRwKeyword = true;
        } else if (ReaderText::AsciiEqCI(cmd, "ClumpBegin")) {
            sawRwKeyword = true;
            if (clumpSaved.size() < 32u) {
                clumpSaved.push_back(ctmStack.back());
                clumpVertBase.push_back(outMesh.vertices.size());
            }
        } else if (ReaderText::AsciiEqCI(cmd, "ClumpEnd")) {
            if (!clumpSaved.empty()) {
                ctmStack.back() = clumpSaved.back();
                clumpSaved.pop_back();
            }
            if (clumpVertBase.size() > 1u) clumpVertBase.pop_back();
        } else if (ReaderText::AsciiEqCI(cmd, "TransformBegin")) {
            if (ctmStack.size() < 32u) ctmStack.push_back(ctmStack.back());
        } else if (ReaderText::AsciiEqCI(cmd, "TransformEnd")) {
            if (ctmStack.size() > 1u) ctmStack.pop_back();
        } else if (ReaderText::AsciiEqCI(cmd, "Identity")) {
            ctmStack.back() = makeIdent();
        } else if (ReaderText::AsciiEqCI(cmd, "Translate")) {
            std::string_view txS, tyS, tzS;
            float tx = 0, ty = 0, tz = 0;
            if (ReaderText::NextTokenSv(ln, txS) && ReaderText::NextTokenSv(ln, tyS) && ReaderText::NextTokenSv(ln, tzS) &&
                ReaderText::ParseFloatSv(txS, tx) && ReaderText::ParseFloatSv(tyS, ty) && ReaderText::ParseFloatSv(tzS, tz))
            {
                auto t = makeIdent();
                t[12] = tx; t[13] = ty; t[14] = tz;
                std::array<float, 16> next{};
                MeshBuild3D::MatMul4RowMajor(t.data(), ctmStack.back().data(), next.data());
                ctmStack.back() = next;
            }
        } else if (ReaderText::AsciiEqCI(cmd, "Scale")) {
            std::string_view sxS, syS, szS;
            float sx = 1, sy = 1, sz = 1;
            if (ReaderText::NextTokenSv(ln, sxS) && ReaderText::NextTokenSv(ln, syS) && ReaderText::NextTokenSv(ln, szS) &&
                ReaderText::ParseFloatSv(sxS, sx) && ReaderText::ParseFloatSv(syS, sy) && ReaderText::ParseFloatSv(szS, sz))
            {
                auto s = makeIdent();
                s[0] = sx; s[5] = sy; s[10] = sz;
                std::array<float, 16> next{};
                MeshBuild3D::MatMul4RowMajor(s.data(), ctmStack.back().data(), next.data());
                ctmStack.back() = next;
            }
        } else if (ReaderText::AsciiEqCI(cmd, "Transform")) {
            std::array<float, 16> m{};
            bool ok16 = true;
            for (int i = 0; i < 16; ++i) {
                std::string_view tok;
                if (!ReaderText::NextTokenSv(ln, tok) || !ReaderText::ParseFloatSv(tok, m[static_cast<size_t>(i)])) {
                    ok16 = false;
                    break;
                }
            }
            if (ok16) ctmStack.back() = m;
        } else if (ReaderText::AsciiEqCI(cmd, "Vertex") || ReaderText::AsciiEqCI(cmd, "VertexExt")) {
            sawRwKeyword = true;
            std::string_view sx, sy, sz;
            float x = 0, y = 0, z = 0;
            if (outMesh.vertices.size() < 1000000u &&
                ReaderText::NextTokenSv(ln, sx) && ReaderText::NextTokenSv(ln, sy) && ReaderText::NextTokenSv(ln, sz) &&
                ReaderText::ParseFloatSv(sx, x) && ReaderText::ParseFloatSv(sy, y) && ReaderText::ParseFloatSv(sz, z))
            {
                outMesh.vertices.push_back(xfPoint(ctmStack.back(), x, y, z));
            }
        } else if (ReaderText::AsciiEqCI(cmd, "Triangle") || ReaderText::AsciiEqCI(cmd, "TriangleExt")) {
            sawRwKeyword = true;
            std::string_view aS, bS, cS;
            int a = 0, b = 0, c = 0;
            if (ReaderText::NextTokenSv(ln, aS) && ReaderText::NextTokenSv(ln, bS) && ReaderText::NextTokenSv(ln, cS) &&
                ReaderText::ParseIntSv(aS, a) && ReaderText::ParseIntSv(bS, b) && ReaderText::ParseIntSv(cS, c))
            {
                const size_t base = clumpVertBase.back();
                if (a >= 1 && b >= 1 && c >= 1) {
                    const size_t i0 = base + static_cast<size_t>(a - 1);
                    const size_t i1 = base + static_cast<size_t>(b - 1);
                    const size_t i2 = base + static_cast<size_t>(c - 1);
                    if (i0 < outMesh.vertices.size() && i1 < outMesh.vertices.size() && i2 < outMesh.vertices.size() &&
                        i0 != i1 && i1 != i2 && i0 != i2 && outMesh.tris.size() < 2000000u)
                    {
                        outMesh.tris.push_back({ static_cast<uint32_t>(i0), static_cast<uint32_t>(i1), static_cast<uint32_t>(i2), {} });
                    }
                }
            }
        } else if (ReaderText::AsciiEqCI(cmd, "Quad") || ReaderText::AsciiEqCI(cmd, "QuadExt")) {
            sawRwKeyword = true;
            std::string_view s0, s1, s2, s3;
            int a = 0, b = 0, c = 0, d = 0;
            if (ReaderText::NextTokenSv(ln, s0) && ReaderText::NextTokenSv(ln, s1) &&
                ReaderText::NextTokenSv(ln, s2) && ReaderText::NextTokenSv(ln, s3) &&
                ReaderText::ParseIntSv(s0, a) && ReaderText::ParseIntSv(s1, b) &&
                ReaderText::ParseIntSv(s2, c) && ReaderText::ParseIntSv(s3, d))
            {
                const size_t base = clumpVertBase.back();
                if (a >= 1 && b >= 1 && c >= 1 && d >= 1) {
                    const size_t i0 = base + static_cast<size_t>(a - 1);
                    const size_t i1 = base + static_cast<size_t>(b - 1);
                    const size_t i2 = base + static_cast<size_t>(c - 1);
                    const size_t i3 = base + static_cast<size_t>(d - 1);
                    if (i0 < outMesh.vertices.size() && i1 < outMesh.vertices.size() &&
                        i2 < outMesh.vertices.size() && i3 < outMesh.vertices.size() &&
                        outMesh.tris.size() + 2u <= 2000000u)
                    {
                        outMesh.tris.push_back({ static_cast<uint32_t>(i0), static_cast<uint32_t>(i1), static_cast<uint32_t>(i2), {} });
                        outMesh.tris.push_back({ static_cast<uint32_t>(i0), static_cast<uint32_t>(i2), static_cast<uint32_t>(i3), {} });
                    }
                }
            }
        } else if (ReaderText::AsciiEqCI(cmd, "Polygon") || ReaderText::AsciiEqCI(cmd, "PolygonExt")) {
            sawRwKeyword = true;
            std::string_view cntS;
            int nv = 0;
            if (ReaderText::NextTokenSv(ln, cntS) && ReaderText::ParseIntSv(cntS, nv) && nv >= 3 && nv <= 256) {
                const size_t base = clumpVertBase.back();
                std::vector<uint32_t> idx;
                idx.reserve(static_cast<size_t>(nv));
                for (int k = 0; k < nv; ++k) {
                    std::string_view vTok;
                    int vi = 0;
                    if (!ReaderText::NextTokenSv(ln, vTok) || !ReaderText::ParseIntSv(vTok, vi) || vi < 1) break;
                    const size_t gi = base + static_cast<size_t>(vi - 1);
                    if (gi >= outMesh.vertices.size()) break;
                    idx.push_back(static_cast<uint32_t>(gi));
                }
                if (static_cast<int>(idx.size()) == nv) {
                    for (size_t k = 1; k + 1 < idx.size() && outMesh.tris.size() < 2000000u; ++k) {
                        outMesh.tris.push_back({ idx[0], idx[k], idx[k + 1], {} });
                    }
                }
            }
        }
    }

    if (!sawRwKeyword || outMesh.vertices.empty() || outMesh.tris.empty()) return false;
    outMesh.formatName = L"RenderWare 2.x Script (.rwx)";
    MeshBuild3D::FinalizeMeshBoundsAndNormals(outMesh);
    return outMesh.loadedOk;
}

} // namespace Formats
