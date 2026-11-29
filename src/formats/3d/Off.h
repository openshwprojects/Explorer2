#pragma once
#include "../common/MeshBuild3D.h"
// Off.h — Geomview Object File Format (.off — OFF, COFF, NOFF, 4OFF, nOFF, STOFF) reader.

namespace Formats {

inline bool ParseOffFile(const std::wstring& ext, const std::vector<uint8_t>& buf, uint64_t fileSize, LoadedMesh3D& mesh,
                 uint64_t generation, const std::atomic<uint64_t>* activeGen) {
    using MeshBuild3D::FinalizeMeshBoundsAndNormals;
    (void)fileSize; (void)generation; (void)activeGen;
    if (ext != L".off" || buf.size() < 8) return false;

    const size_t nulScan = std::min<size_t>(buf.size(), 4096u);
    for (size_t i = 0; i < nulScan; ++i) {
        if (buf[i] == 0) return false;
    }

    std::string_view sv = ReaderText::StripUtf8Bom(
        std::string_view(reinterpret_cast<const char*>(buf.data()), buf.size()));
    size_t pos = 0;
    while (pos < sv.size() && (sv[pos] == ' ' || sv[pos] == '\t' || sv[pos] == '\r' || sv[pos] == '\n')) ++pos;

    // Parse optional Geomview OFF header prefix flags: [ST][C][N][4][n]OFF
    const size_t kwStart = pos;
    bool is4Off = false;
    bool isnOff = false;
    while (pos < sv.size() && ((sv[pos] >= 'A' && sv[pos] <= 'Z') || sv[pos] == '4' || sv[pos] == 'n')) {
        if (sv[pos] == '4') is4Off = true;
        if (sv[pos] == 'n') isnOff = true;
        ++pos;
    }
    const size_t kwLen = pos - kwStart;
    if (kwLen < 3 || kwLen > 9 || sv.substr(pos - 3, 3) != "OFF") return false;
    for (size_t i = 0; i + 3 < kwLen; ++i) {
        const char c = sv[kwStart + i];
        if (c != 'S' && c != 'T' && c != 'C' && c != 'N' && c != '4' && c != 'n') return false;
    }
    if (pos < sv.size() && sv[pos] != ' ' && sv[pos] != '\t' && sv[pos] != '\r' && sv[pos] != '\n' && sv[pos] != '#') {
        return false;
    }

    auto skipWsAndComments = [&]() {
        while (pos < sv.size()) {
            const char c = sv[pos];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') { ++pos; continue; }
            if (c == '#') { while (pos < sv.size() && sv[pos] != '\n') ++pos; continue; }
            break;
        }
    };
    auto nextGlobalTok = [&](std::string_view& outTok) -> bool {
        skipWsAndComments();
        if (pos >= sv.size()) return false;
        const size_t start = pos;
        while (pos < sv.size() && sv[pos] != ' ' && sv[pos] != '\t' && sv[pos] != '\r' && sv[pos] != '\n' && sv[pos] != '#') {
            ++pos;
        }
        outTok = sv.substr(start, pos - start);
        return !outTok.empty();
    };

    uint64_t spaceDim = 3;
    if (isnOff) {
        std::string_view dimTok;
        if (!nextGlobalTok(dimTok) || !ReaderText::ParseUint64Sv(dimTok, spaceDim) || spaceDim < 3 || spaceDim > 16) {
            return false;
        }
    }

    std::string_view nvTok, nfTok, neTok;
    uint64_t nv64 = 0, nf64 = 0, ne64 = 0;
    if (!nextGlobalTok(nvTok) || !ReaderText::ParseUint64Sv(nvTok, nv64)) return false;
    if (!nextGlobalTok(nfTok) || !ReaderText::ParseUint64Sv(nfTok, nf64)) return false;
    if (!nextGlobalTok(neTok) || !ReaderText::ParseUint64Sv(neTok, ne64)) return false;
    (void)ne64;

    if (nv64 < 3 || nv64 > 5000000ULL || nf64 == 0 || nf64 > 10000000ULL) return false;
    const size_t nv = static_cast<size_t>(nv64);
    const size_t nf = static_cast<size_t>(nf64);

    mesh.vertices.clear();
    mesh.tris.clear();
    mesh.formatName = L"OFF 3D Mesh";
    mesh.vertices.reserve(std::min<size_t>(nv, 65536u));
    mesh.tris.reserve(std::min<size_t>(nf, 65536u));

    for (size_t i = 0; i < nv; ++i) {
        skipWsAndComments();
        if (pos >= sv.size()) { mesh.vertices.clear(); return false; }
        std::string_view ln;
        ReaderText::NextLineSv(sv, pos, ln);
        const size_t hashPos = ln.find('#');
        if (hashPos != std::string_view::npos) ln = ln.substr(0, hashPos);

        std::string_view tx, ty, tz;
        float vx = 0.0f, vy = 0.0f, vz = 0.0f;
        if (!ReaderText::NextTokenSv(ln, tx) || !ReaderText::ParseFloatSv(tx, vx) ||
            !ReaderText::NextTokenSv(ln, ty) || !ReaderText::ParseFloatSv(ty, vy) ||
            !ReaderText::NextTokenSv(ln, tz) || !ReaderText::ParseFloatSv(tz, vz))
        {
            mesh.vertices.clear();
            return false;
        }
        // Skip extra nOFF coordinates beyond 3D before optional 4OFF homogeneous `w`
        for (uint64_t d = 3; d < spaceDim; ++d) {
            std::string_view td;
            float vd = 0.0f;
            if (!ReaderText::NextTokenSv(ln, td) || !ReaderText::ParseFloatSv(td, vd)) {
                mesh.vertices.clear();
                return false;
            }
        }
        if (is4Off) {
            std::string_view tw;
            float vw = 1.0f;
            if (!ReaderText::NextTokenSv(ln, tw) || !ReaderText::ParseFloatSv(tw, vw)) {
                mesh.vertices.clear();
                return false;
            }
            if (std::fabs(vw) > 1e-6f && std::fabs(vw - 1.0f) > 1e-6f) {
                vx /= vw; vy /= vw; vz /= vw;
            }
        }
        mesh.vertices.push_back({ vx, vy, vz });
    }

    std::vector<uint32_t> faceIdx;
    faceIdx.reserve(16);
    for (size_t f = 0; f < nf; ++f) {
        skipWsAndComments();
        if (pos >= sv.size()) { mesh.vertices.clear(); mesh.tris.clear(); return false; }
        std::string_view ln;
        ReaderText::NextLineSv(sv, pos, ln);
        const size_t hashPos = ln.find('#');
        if (hashPos != std::string_view::npos) ln = ln.substr(0, hashPos);

        std::string_view nTok;
        int64_t n = 0;
        if (!ReaderText::NextTokenSv(ln, nTok) || !ReaderText::ParseInt64Sv(nTok, n) || n < 3 || n > 65536) {
            mesh.vertices.clear();
            mesh.tris.clear();
            return false;
        }
        faceIdx.clear();
        for (int64_t k = 0; k < n; ++k) {
            std::string_view vTok;
            uint64_t vi = 0;
            if (!ReaderText::NextTokenSv(ln, vTok) || !ReaderText::ParseUint64Sv(vTok, vi) || vi >= mesh.vertices.size()) {
                mesh.vertices.clear();
                mesh.tris.clear();
                return false;
            }
            faceIdx.push_back(static_cast<uint32_t>(vi));
        }
        for (size_t k = 1; k + 1 < faceIdx.size(); ++k) {
            if (faceIdx[0] != faceIdx[k] && faceIdx[k] != faceIdx[k + 1] && faceIdx[0] != faceIdx[k + 1]) {
                mesh.tris.push_back({ faceIdx[0], faceIdx[k], faceIdx[k + 1], {} });
            }
        }
    }

    if (mesh.tris.empty()) {
        mesh.vertices.clear();
        return false;
    }
    FinalizeMeshBoundsAndNormals(mesh);
    return mesh.loadedOk;
}

} // namespace Formats
