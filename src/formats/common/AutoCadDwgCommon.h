#pragma once
// AutoCadDwgCommon.h — The core of the DWG reader
// Part of MeshFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailCadDcc {
// AutoCAD Native Drawing (.dwg — unencrypted R11/R12 AC1009 3DFACE / LINE entities; returns false on compressed/encrypted/empty)
inline bool ParseAutoCadDwg(const uint8_t* data, size_t size, LoadedMesh3D& mesh) {
    using namespace DetailDccScene;
    if (size < 64 || std::memcmp(data, "AC10", 4) != 0) return false;
    mesh.formatName = L"AutoCAD Native Drawing (.dwg)";

    // AC1009 (AutoCAD R11/R12) stores unencrypted entity records between entities_start (0x14) and entities_end (0x18)
    if (std::memcmp(data, "AC1009", 6) == 0 && size >= 0x20) {
        uint32_t entStart = RdU32LE(data + 0x14);
        uint32_t entEnd   = RdU32LE(data + 0x18);
        if (entStart >= 0x20 && entEnd > entStart && entEnd <= size) {
            size_t p = entStart;
            while (p + 8 <= entEnd && mesh.tris.size() < 200000) {
                uint8_t eType = data[p];
                uint8_t flag  = data[p + 1];
                uint16_t rLen = RdU16LE(data + p + 2);
                if (rLen < 8 || p + rLen > entEnd) break;
                // Skip header fields: type(1)+flag(1)+len(2)+layer(2)+opts(2) [+color(1) if flag&1] [+ltype(1) if flag&2] [+elev(8) if (flag&4 && eType!=1 && eType!=22)]
                size_t ep = p + 8;
                if (flag & 0x01u) ++ep;
                if (flag & 0x02u) ++ep;
                if (eType == 1 && ep + 48 <= p + rLen) { // LINE (3D start + 3D end doubles when flag&4, or 2D doubles)
                    bool is3D = (flag & 0x04u) != 0;
                    if (is3D && ep + 48 <= p + rLen) {
                        Vec3f a = { static_cast<float>(RdF64LE(data + ep + 0)),  static_cast<float>(RdF64LE(data + ep + 16)), static_cast<float>(-RdF64LE(data + ep + 8)) };
                        Vec3f b = { static_cast<float>(RdF64LE(data + ep + 24)), static_cast<float>(RdF64LE(data + ep + 40)), static_cast<float>(-RdF64LE(data + ep + 32)) };
                        AddLineStrut(mesh, a, b, 0.04f);
                    } else if (!is3D && ep + 32 <= p + rLen) {
                        Vec3f a = { static_cast<float>(RdF64LE(data + ep + 0)),  0.0f, static_cast<float>(-RdF64LE(data + ep + 8)) };
                        Vec3f b = { static_cast<float>(RdF64LE(data + ep + 16)), 0.0f, static_cast<float>(-RdF64LE(data + ep + 24)) };
                        AddLineStrut(mesh, a, b, 0.04f);
                    }
                } else if (eType == 22 && ep + 96 <= p + rLen) { // 3DFACE: 4 * double[3] = 96 bytes
                    uint32_t b = static_cast<uint32_t>(mesh.vertices.size());
                    for (int k = 0; k < 4; ++k) {
                        double x = RdF64LE(data + ep + k * 24 + 0);
                        double y = RdF64LE(data + ep + k * 24 + 8);
                        double z = RdF64LE(data + ep + k * 24 + 16);
                        mesh.vertices.push_back({ static_cast<float>(x), static_cast<float>(z), static_cast<float>(-y) });
                    }
                    mesh.tris.push_back({ b + 0, b + 1, b + 2, {} });
                    mesh.tris.push_back({ b + 0, b + 2, b + 3, {} });
                }
                p += rLen;
            }
        }
    }
    return !mesh.vertices.empty() && !mesh.tris.empty();
}

} // namespace DetailCadDcc

} // namespace Formats
