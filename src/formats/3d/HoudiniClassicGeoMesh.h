#pragma once
// HoudiniClassicGeoMesh.h — SideFX Houdini Classic PGEOMETRY ASCII (.geo) 3D Mesh Reader

namespace Formats {

inline bool ParseHoudiniClassicGeoMesh(const uint8_t* data, size_t size, LoadedMesh3D& outMesh) {
    if (!data || size < 24u) return false;
    std::string_view sv(reinterpret_cast<const char*>(data), size);
    if (sv.find('\0') != std::string_view::npos) return false;
    sv = ReaderText::StripUtf8Bom(sv);
    sv = ReaderText::TrimSv(sv);
    if (!ReaderText::StartsWithCI(sv, "PGEOMETRY")) return false;

    // Tokenize skipping '(' ')' '[' ']' ',' ':' punctuation for PGEOMETRY V5 stream
    size_t pos = 0u;
    auto nextGeoTok = [&](std::string_view& outTok) -> bool {
        while (pos < sv.size()) {
            const char c = sv[pos];
            if (c <= ' ' || c == ',' || c == '(' || c == ')' || c == '[' || c == ']') {
                ++pos;
                continue;
            }
            if (c == '#') {
                while (pos < sv.size() && sv[pos] != '\n') ++pos;
                continue;
            }
            if (c == '"' || c == '\'') {
                const char q = c;
                ++pos;
                const size_t s = pos;
                while (pos < sv.size() && sv[pos] != q) {
                    if (sv[pos] == '\\' && pos + 1u < sv.size()) ++pos;
                    ++pos;
                }
                outTok = sv.substr(s, pos - s);
                if (pos < sv.size()) ++pos;
                return true;
            }
            if (c == ':' || c == '<') {
                outTok = sv.substr(pos, 1u);
                ++pos;
                return true;
            }
            const size_t s = pos;
            while (pos < sv.size()) {
                const char ch = sv[pos];
                if (ch <= ' ' || ch == ',' || ch == '(' || ch == ')' || ch == '[' || ch == ']' || ch == ':' || ch == '<') break;
                ++pos;
            }
            outTok = sv.substr(s, pos - s);
            return true;
        }
        return false;
    };

    int nPoints = -1;
    int nPrims  = -1;
    std::string_view tok;
    // Read header up to first point coordinates (after "NPrims <m>" and optional "NPointGroups..." / "PointAttrib...")
    while (nextGeoTok(tok)) {
        if (ReaderText::AsciiEqCI(tok, "NPoints")) {
            std::string_view numS;
            if (!nextGeoTok(numS) || !ReaderText::ParseIntSv(numS, nPoints)) return false;
        } else if (ReaderText::AsciiEqCI(tok, "NPrims")) {
            std::string_view numS;
            if (!nextGeoTok(numS) || !ReaderText::ParseIntSv(numS, nPrims)) return false;
        } else if (ReaderText::AsciiEqCI(tok, "NPointGroups") || ReaderText::AsciiEqCI(tok, "NPrimGroups")) {
            std::string_view grpCntS;
            int nGrp = 0;
            if (!nextGeoTok(grpCntS) || !ReaderText::ParseIntSv(grpCntS, nGrp) || nGrp < 0) return false;
        } else if (ReaderText::AsciiEqCI(tok, "PointAttrib") ||
                   ReaderText::AsciiEqCI(tok, "VertexAttrib") ||
                   ReaderText::AsciiEqCI(tok, "PrimitiveAttrib") ||
                   ReaderText::AsciiEqCI(tok, "DetailAttrib"))
        {
            // Newer Houdini H9/H10 ASCII `.geo` keyword variant; skip until coordinate lines
            continue;
        } else if (ReaderText::AsciiEqCI(tok, "NPointAttrib") ||
                   ReaderText::AsciiEqCI(tok, "NVertexAttrib") ||
                   ReaderText::AsciiEqCI(tok, "NPrimAttrib") ||
                   ReaderText::AsciiEqCI(tok, "NAttrib"))
        {
            const bool isFinalDetailAttr = ReaderText::AsciiEqCI(tok, "NAttrib");
            std::string_view cntS;
            int nAttr = 0;
            if (!nextGeoTok(cntS) || !ReaderText::ParseIntSv(cntS, nAttr) || nAttr < 0 || nAttr > 256) return false;
            if (nAttr > 0) {
                // Skip attribute definitions (name size type default...)
                for (int a = 0; a < nAttr; ++a) {
                    std::string_view aName, aSzS, aType;
                    int aSz = 0;
                    if (!nextGeoTok(aName) || !nextGeoTok(aSzS) || !ReaderText::ParseIntSv(aSzS, aSz) || !nextGeoTok(aType)) return false;
                    const int skipVals = ReaderText::AsciiEqCI(aType, "index") ? 1 : std::max(1, aSz);
                    std::string_view dummy;
                    for (int k = 0; k < skipVals; ++k) nextGeoTok(dummy);
                }
            }
            if (isFinalDetailAttr) break;
        } else if (nPoints >= 0 && nPrims >= 0) {
            float testF = 0.0f;
            if (ReaderText::ParseFloatSv(tok, testF)) {
                // Rewind pos to start of this float!
                pos = static_cast<size_t>(tok.data() - sv.data());
                break;
            }
        }
    }

    if (nPoints <= 0 || nPoints > 1000000 || nPrims <= 0 || nPrims > 2000000) return false;

    outMesh.vertices.reserve(static_cast<size_t>(nPoints));
    for (int i = 0; i < nPoints; ++i) {
        // Each point in PGEOMETRY V5 has 4 floats: x y z w [optional point attributes before next line]
        // Read line-by-line from `pos` for reliable point attribute skipping!
        while (pos < sv.size() && (sv[pos] == ' ' || sv[pos] == '\t' || sv[pos] == '\r' || sv[pos] == '\n')) ++pos;
        std::string_view ln;
        if (!ReaderText::NextLineSv(sv, pos, ln)) return false;
        // Strip '(' ')' '[' ']' cleanly
        float vals[4] = { 0, 0, 0, 1.0f };
        int got = 0;
        size_t lp = 0;
        while (lp < ln.size() && got < 4) {
            while (lp < ln.size() && (ln[lp] <= ' ' || ln[lp] == '(' || ln[lp] == ')' || ln[lp] == ',')) ++lp;
            size_t le = lp;
            while (le < ln.size() && ln[le] > ' ' && ln[le] != '(' && ln[le] != ')' && ln[le] != ',' && ln[le] != '[') ++le;
            if (le > lp) {
                if (!ReaderText::ParseFloatSv(ln.substr(lp, le - lp), vals[got])) return false;
                ++got;
            }
            lp = le;
        }
        if (got < 3) return false;
        const float invW = (std::fabs(vals[3]) > 1e-7f) ? (1.0f / vals[3]) : 1.0f;
        outMesh.vertices.push_back({ vals[0] * invW, vals[1] * invW, vals[2] * invW });
    }

    auto readOnePoly = [&](bool& outOk) -> bool {
        outOk = false;
        std::string_view nvTok, sepTok;
        int nv = 0;
        if (!nextGeoTok(nvTok) || !ReaderText::ParseIntSv(nvTok, nv) || nv < 2 || nv > 512) return false;
        if (!nextGeoTok(sepTok) || (sepTok != "<" && sepTok != ":")) return false; // '<' = closed polygon, ':' = open polyline
        const bool isClosed = (sepTok == "<");
        std::vector<uint32_t> idx;
        idx.reserve(static_cast<size_t>(nv));
        for (int k = 0; k < nv; ++k) {
            std::string_view vTok;
            int vi = -1;
            if (!nextGeoTok(vTok) || !ReaderText::ParseIntSv(vTok, vi) ||
                vi < 0 || static_cast<size_t>(vi) >= outMesh.vertices.size())
            {
                return false;
            }
            idx.push_back(static_cast<uint32_t>(vi));
        }
        if (isClosed && idx.size() >= 3u) {
            for (size_t k = 1u; k + 1u < idx.size() && outMesh.tris.size() < 2000000u; ++k) {
                outMesh.tris.push_back({ idx[0], idx[k], idx[k + 1u], {} });
            }
        } else if (idx.size() >= 2u) {
            for (size_t k = 0u; k + 1u < idx.size() && outMesh.tris.size() < 2000000u; ++k) {
                MeshBuild3D::EmitEdgeStrut(outMesh, outMesh.vertices[idx[k]], outMesh.vertices[idx[k + 1u]], 0.02f);
            }
        }
        outOk = true;
        return true;
    };

    while (nextGeoTok(tok)) {
        if (ReaderText::AsciiEqCI(tok, "beginExtra")) break;
        if (ReaderText::AsciiEqCI(tok, "Run")) {
            std::string_view cntS, typeS;
            int runCnt = 0;
            if (nextGeoTok(cntS) && ReaderText::ParseIntSv(cntS, runCnt) && nextGeoTok(typeS) &&
                ReaderText::AsciiEqCI(typeS, "Poly") && runCnt > 0 && runCnt <= 2000000)
            {
                for (int r = 0; r < runCnt; ++r) {
                    bool okPoly = false;
                    if (!readOnePoly(okPoly)) break;
                }
            }
        } else if (ReaderText::AsciiEqCI(tok, "Poly")) {
            bool okPoly = false;
            readOnePoly(okPoly);
        }
    }

    if (outMesh.vertices.empty() || outMesh.tris.empty()) return false;
    outMesh.formatName = L"Houdini Classic Geometry (.geo)";
    MeshBuild3D::FinalizeMeshBoundsAndNormals(outMesh);
    return outMesh.loadedOk;
}

} // namespace Formats
