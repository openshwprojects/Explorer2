#pragma once
// MagicaVoxelXraw.h — MagicaVoxel Extended Raw Volume (.xraw — "XRAW") 3D Voxel Reader

namespace Formats {

inline bool ParseMagicaVoxelXraw(const uint8_t* data, size_t size, LoadedMesh3D& outMesh) {
    // 24-byte XRAW header:
    //  +0: "XRAW" (4B)
    //  +4: colorChannelDataType (0=u8, 1=i8, 2=u16, 3=f32)
    //  +5: numColorChannels (1..4, typically 4)
    //  +6: bitsPerChannel (8, 16, 32)
    //  +7: bitsPerIndex (0=direct color, 8=u8 palette index, 16=u16 palette index)
    //  +8: width (u32), +12: depth/y (u32), +16: height/z (u32), +20: numPaletteColors (u32)
    if (!data || size < 25u || std::memcmp(data, "XRAW", 4) != 0) return false;

    const uint8_t numChan     = data[5u];
    const uint8_t bitsPerChan = data[6u];
    const uint8_t bitsPerIdx  = data[7u];
    const uint32_t sx         = ByteIO::RdU32LE(data + 8u);
    const uint32_t sy         = ByteIO::RdU32LE(data + 12u);
    const uint32_t sz         = ByteIO::RdU32LE(data + 16u);
    const uint32_t palColors  = ByteIO::RdU32LE(data + 20u);

    if (numChan == 0u || numChan > 4u) return false;
    if (!(bitsPerChan == 8u || bitsPerChan == 16u || bitsPerChan == 32u)) return false;
    if (!(bitsPerIdx == 0u || bitsPerIdx == 8u || bitsPerIdx == 16u)) return false;
    if (sx == 0u || sy == 0u || sz == 0u || sx > 512u || sy > 512u || sz > 512u) return false;

    const uint64_t totalCells = static_cast<uint64_t>(sx) * sy * sz;
    if (totalCells > 16ULL * 1024ULL * 1024ULL) return false;

    const size_t bytesPerColor = static_cast<size_t>(numChan) * (bitsPerChan / 8u);
    const size_t bytesPerVoxel = (bitsPerIdx == 0u) ? bytesPerColor : (bitsPerIdx / 8u);
    const uint64_t voxDataBytes = totalCells * bytesPerVoxel;
    const uint64_t palBytes     = (bitsPerIdx == 0u) ? 0ULL : (static_cast<uint64_t>(palColors) * bytesPerColor);
    if (voxDataBytes > size - 24u || palBytes > size - 24u - static_cast<size_t>(voxDataBytes)) return false;

    const uint8_t* voxPtr = data + 24u;
    std::vector<VoxelMesh3D::VoxelCoord> solid;
    solid.reserve(std::min<size_t>(static_cast<size_t>(totalCells), 65536u));

    for (uint32_t z = 0u; z < sz; ++z) {
        for (uint32_t y = 0u; y < sy; ++y) {
            for (uint32_t x = 0u; x < sx; ++x) {
                const size_t idx = (static_cast<size_t>(z) * sy + y) * sx + x;
                const uint8_t* vp = voxPtr + idx * bytesPerVoxel;
                bool occupied = false;
                if (bitsPerIdx == 8u) {
                    occupied = (vp[0] != 0u); // index 0 in XRAW is empty space
                } else if (bitsPerIdx == 16u) {
                    occupied = (ByteIO::RdU16LE(vp) != 0u);
                } else {
                    // Direct RGBA/channels: alpha (last channel if 4ch) > 0, else any non-zero channel
                    if (numChan == 4u && bitsPerChan == 8u) {
                        occupied = (vp[3] != 0u);
                    } else {
                        for (size_t b = 0; b < bytesPerVoxel; ++b) {
                            if (vp[b] != 0u) { occupied = true; break; }
                        }
                    }
                }
                if (occupied) {
                    // Map MagicaVoxel (X right, Y depth, Z up) -> Explorer2 (X right, Y up, Z depth)
                    solid.push_back({ static_cast<int32_t>(x), static_cast<int32_t>(z), static_cast<int32_t>(y) });
                    if (solid.size() >= 1500000u) break;
                }
            }
        }
    }

    if (solid.empty()) return false;
    if (!VoxelMesh3D::EmitExposedVoxelFaces(solid, outMesh)) return false;
    outMesh.formatName = L"MagicaVoxel XRAW Volume (.xraw)";
    MeshBuild3D::FinalizeMeshBoundsAndNormals(outMesh);
    return outMesh.loadedOk;
}

} // namespace Formats
