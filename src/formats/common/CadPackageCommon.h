#pragma once
// CadPackageCommon.h — Placements, XML attributes and compressed streams of the CAD package readers
// Part of MeshFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace CadPkgDetail {

// little-endian loads (ByteIO.h)
inline uint16_t RdU16(const uint8_t* p) { return ::Explorer2::ByteIO::RdU16LE(p); }
inline uint32_t RdU32(const uint8_t* p) { return ::Explorer2::ByteIO::RdU32LE(p); }
inline float RdF32(const uint8_t* p) { return ::Explorer2::ByteIO::RdF32LE(p); }
inline double RdF64(const uint8_t* p) { return ::Explorer2::ByteIO::RdF64LE(p); }

struct Placement3D {
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    float qx = 0.0f, qy = 0.0f, qz = 0.0f, qw = 1.0f;

    Vec3f Apply(const Vec3f& v) const {
        float n2 = qx * qx + qy * qy + qz * qz + qw * qw;
        float x = qx, y = qy, z = qz, w = qw;
        if (std::isfinite(n2) && n2 > 1e-12f) {
            float inv = 1.0f / std::sqrt(n2);
            x *= inv; y *= inv; z *= inv; w *= inv;
        } else {
            x = y = z = 0.0f; w = 1.0f;
        }
        float tx = 2.0f * (y * v.z - z * v.y);
        float ty = 2.0f * (z * v.x - x * v.z);
        float tz = 2.0f * (x * v.y - y * v.x);
        return {
            v.x + w * tx + (y * tz - z * ty) + px,
            v.y + w * ty + (z * tx - x * tz) + py,
            v.z + w * tz + (x * ty - y * tx) + pz
        };
    }
};

inline std::string_view XmlAttrValue(std::string_view tag, std::string_view keyName) {
    size_t pos = 0;
    while (pos < tag.size()) {
        size_t eq = tag.find('=', pos);
        if (eq == std::string_view::npos) break;
        size_t ke = eq;
        while (ke > pos && (tag[ke - 1] == ' ' || tag[ke - 1] == '\t')) --ke;
        size_t ks = ke;
        while (ks > pos && (std::isalnum(static_cast<unsigned char>(tag[ks - 1])) || tag[ks - 1] == '_')) --ks;
        std::string_view k = tag.substr(ks, ke - ks);
        size_t vs = eq + 1;
        while (vs < tag.size() && (tag[vs] == ' ' || tag[vs] == '\t')) ++vs;
        if (vs < tag.size() && (tag[vs] == '"' || tag[vs] == '\'')) {
            char q = tag[vs++];
            size_t ve = tag.find(q, vs);
            if (ve == std::string_view::npos) break;
            if (k == keyName) return tag.substr(vs, ve - vs);
            pos = ve + 1;
        } else {
            pos = vs + 1;
        }
    }
    return {};
}

inline float ParseAttrFloat(std::string_view tag, std::string_view keyName, float defVal = 0.0f) {
    std::string_view sv = XmlAttrValue(tag, keyName);
    if (sv.empty()) return defVal;
    float v = defVal;
    auto r = std::from_chars(sv.data(), sv.data() + sv.size(), v);
    return (r.ec == std::errc{} && std::isfinite(v)) ? v : defVal;
}

inline void AppendSubMeshPlaced(const LoadedMesh3D& part, const Placement3D& pl, LoadedMesh3D& dst) {
    if (part.vertices.empty() || part.tris.empty()) return;
    uint32_t base = static_cast<uint32_t>(dst.vertices.size());
    dst.vertices.reserve(dst.vertices.size() + part.vertices.size());
    for (const Vec3f& v : part.vertices) {
        dst.vertices.push_back(pl.Apply(v));
    }
    dst.tris.reserve(dst.tris.size() + part.tris.size());
    for (const auto& t : part.tris) {
        dst.tris.push_back({ base + t.i0, base + t.i1, base + t.i2, {} });
    }
}

inline void AppendSubMeshMat4(const LoadedMesh3D& part, const double m[16], LoadedMesh3D& dst) {
    if (part.vertices.empty() || part.tris.empty()) return;
    uint32_t base = static_cast<uint32_t>(dst.vertices.size());
    dst.vertices.reserve(dst.vertices.size() + part.vertices.size());
    for (const Vec3f& v : part.vertices) {
        // Row-major 4x4 [m0..m3; m4..m7; m8..m11; 0 0 0 1]
        double x = m[0] * v.x + m[1] * v.y + m[2]  * v.z + m[3];
        double y = m[4] * v.x + m[5] * v.y + m[6]  * v.z + m[7];
        double z = m[8] * v.x + m[9] * v.y + m[10] * v.z + m[11];
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) { x = y = z = 0.0; }
        dst.vertices.push_back({ static_cast<float>(x), static_cast<float>(y), static_cast<float>(z) });
    }
    dst.tris.reserve(dst.tris.size() + part.tris.size());
    for (const auto& t : part.tris) {
        dst.tris.push_back({ base + t.i0, base + t.i1, base + t.i2, {} });
    }
}

// Parse FreeCAD Binary Mesh (.bms: uint32 nPts, nPts*float3, uint32 nFacets, nFacets * uint32[6] (v0,v1,v2, n0,n1,n2))
inline bool ParseFreeCadBinaryMeshStream(const uint8_t* data, size_t size, LoadedMesh3D& out) {
    if (!data || size < 20) return false;
    uint32_t nPts = RdU32(data + 0);
    if (nPts < 3 || nPts > 4000000u) return false;
    size_t posAfterPts = 4u + static_cast<size_t>(nPts) * 12u;
    if (posAfterPts + 4u > size) return false;
    uint32_t nFacets = RdU32(data + posAfterPts);
    size_t facetStride = 24u; // 3 vertex indices + 3 neighbor indices
    if (nFacets < 1 || nFacets > 4000000u) return false;
    if (posAfterPts + 4u + static_cast<uint64_t>(nFacets) * facetStride > size) {
        facetStride = 12u; // compact 3-index variant
        if (posAfterPts + 4u + static_cast<uint64_t>(nFacets) * facetStride > size) return false;
    }
    out.vertices.reserve(nPts);
    for (uint32_t i = 0; i < nPts; ++i) {
        const uint8_t* vp = data + 4u + static_cast<size_t>(i) * 12u;
        float x = RdF32(vp + 0), y = RdF32(vp + 4), z = RdF32(vp + 8);
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return false;
        out.vertices.push_back({ x, y, z });
    }
    const uint8_t* fp = data + posAfterPts + 4u;
    for (uint32_t f = 0; f < nFacets; ++f) {
        uint32_t i0 = RdU32(fp + static_cast<size_t>(f) * facetStride + 0);
        uint32_t i1 = RdU32(fp + static_cast<size_t>(f) * facetStride + 4);
        uint32_t i2 = RdU32(fp + static_cast<size_t>(f) * facetStride + 8);
        if (i0 >= nPts || i1 >= nPts || i2 >= nPts) return false;
        if (i0 != i1 && i1 != i2 && i0 != i2) out.tris.push_back({ i0, i1, i2, {} });
    }
    return !out.tris.empty();
}

// Try inflating an RSe / Solid Edge OLE2 stream (raw zlib at offset 0, +4, +8, +12, or +16)
inline bool TryInflateCadStream(const std::vector<uint8_t>& raw, std::vector<uint8_t>& outInflated) {
    outInflated.clear();
    for (size_t off : { size_t(0), size_t(4), size_t(8), size_t(12), size_t(16) }) {
        if (off + 6 >= raw.size()) break;
        uint8_t b0 = raw[off], b1 = raw[off + 1];
        if ((b0 == 0x78) && ((((static_cast<uint16_t>(b0) << 8) | b1) % 31u) == 0u)) {
            if (ZipDeflate::InflateZlib(raw.data() + off, raw.size() - off, outInflated, 64 * 1024 * 1024) &&
                !outInflated.empty())
            {
                return true;
            }
        }
    }
    return false;
}

inline bool TryDecodeCadPayloadBuffer(const uint8_t* data, size_t size, LoadedMesh3D& dst) {
    if (!data || size < 16) return false;
    std::string_view sv(reinterpret_cast<const char*>(data), size);
    LoadedMesh3D sub;
    if (sv.find("DBRep_DrawableShape") != std::string_view::npos || sv.find("CASCADE Topology") != std::string_view::npos) {
        if (ParseCadKernelArchiveOrStream(data, size, L".brep", sub)) {
            AppendSubMeshPlaced(sub, {}, dst);
            return true;
        }
    }
    if (size >= 15 && (std::memcmp(data, "ACIS BinaryFile", 15) == 0 || std::memcmp(data, "ASM BinaryFile", 14) == 0)) {
        if (ParseCadKernelArchiveOrStream(data, size, L".sab", sub)) {
            AppendSubMeshPlaced(sub, {}, dst);
            return true;
        }
    }
    if (sv.substr(0, std::min<size_t>(size, 256)).find("ACIS ") != std::string_view::npos ||
        (size >= 8 && std::isdigit(static_cast<unsigned char>(data[0])) && sv.find("body ") != std::string_view::npos && sv.find("End-of-ACIS") != std::string_view::npos))
    {
        if (ParseCadKernelArchiveOrStream(data, size, L".sat", sub)) {
            AppendSubMeshPlaced(sub, {}, dst);
            return true;
        }
    }
    if ((size >= 4 && data[0] == 'P' && data[1] == 'S' && data[2] == 0) ||
        sv.find("**END_OF_HEADER**") != std::string_view::npos)
    {
        if (ParseCadKernelArchiveOrStream(data, size, L".x_b", sub) ||
            ParseCadKernelArchiveOrStream(data, size, L".x_t", sub)) {
            AppendSubMeshPlaced(sub, {}, dst);
            return true;
        }
    }
    if (sv.find("**PART") != std::string_view::npos || sv.find("T-_SCH") != std::string_view::npos ||
        sv.find("SCH_TXT") != std::string_view::npos || sv.find("PARASOLID") != std::string_view::npos)
    {
        if (ParseCadKernelArchiveOrStream(data, size, L".x_t", sub)) {
            AppendSubMeshPlaced(sub, {}, dst);
            return true;
        }
    }
    return false;
}

} // namespace CadPkgDetail

} // namespace Formats
