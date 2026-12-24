#pragma once
// DccSceneCommon.h — Float reads and struts for the DCC scene readers
// Part of MeshFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailDccScene {

using ::Explorer2::ByteIO::RdU16BE;
using ::Explorer2::ByteIO::RdU32BE;
using ::Explorer2::ByteIO::RdU64BE;
// float loads that take a non-finite value as 0 (ByteIO.h)
inline float RdF32BE(const uint8_t* p) { return ::Explorer2::ByteIO::RdFiniteF32BE(p); }

using ::Explorer2::ByteIO::RdU16LE;
using ::Explorer2::ByteIO::RdU32LE;
using ::Explorer2::ByteIO::RdU64LE;
inline float RdF32LE(const uint8_t* p) { return ::Explorer2::ByteIO::RdFiniteF32LE(p); }
inline double RdF64LE(const uint8_t* p) { return ::Explorer2::ByteIO::RdFiniteF64LE(p); }

inline void AddLineStrut(LoadedMesh3D& mesh, Vec3f p0, Vec3f p1, float radius) {
    Vec3f d = { p1.x - p0.x, p1.y - p0.y, p1.z - p0.z };
    float len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (len < 1e-6f) return;
    Vec3f ref = (std::fabs(d.y) < 0.9f * len) ? Vec3f{ 0.0f, 1.0f, 0.0f } : Vec3f{ 1.0f, 0.0f, 0.0f };
    Vec3f n1 = DetailStep::StepScale(DetailStep::StepNorm(DetailStep::StepCross(d, ref)), radius);
    Vec3f n2 = DetailStep::StepScale(DetailStep::StepNorm(DetailStep::StepCross(d, n1)), radius);
    uint32_t b = static_cast<uint32_t>(mesh.vertices.size());
    mesh.vertices.push_back(DetailStep::StepAdd(p0, n1));
    mesh.vertices.push_back(DetailStep::StepAdd(p0, n2));
    mesh.vertices.push_back(DetailStep::StepSub(p0, n1));
    mesh.vertices.push_back(DetailStep::StepSub(p0, n2));
    mesh.vertices.push_back(DetailStep::StepAdd(p1, n1));
    mesh.vertices.push_back(DetailStep::StepAdd(p1, n2));
    mesh.vertices.push_back(DetailStep::StepSub(p1, n1));
    mesh.vertices.push_back(DetailStep::StepSub(p1, n2));
    for (uint32_t i = 0; i < 4; ++i) {
        uint32_t ni = (i + 1) & 3u;
        mesh.tris.push_back({ b + i, b + ni, b + 4 + ni, {} });
        mesh.tris.push_back({ b + i, b + 4 + ni, b + 4 + i, {} });
    }
}

// ============================================================================
// Pixar OpenUSD Crate (PXR-USDC) LZ4 & Integer Delta/Bitpack Decompressors
// ============================================================================

} // namespace DetailDccScene
} // namespace Formats
