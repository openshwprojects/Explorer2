#pragma once
// GameAxisCommon.h — Axis conventions of the Blizzard and BSP readers
// Part of MeshFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace BlizzDetail {

inline Vec3f BlizzZUpToViewport(float x, float y, float z) {
    return { x, z, -y };
}

} // namespace BlizzDetail

namespace BspGeoDetail {

using ::Explorer2::ByteIO::RdU16LE;
using ::Explorer2::ByteIO::RdI16LE;
using ::Explorer2::ByteIO::RdU32LE;
using ::Explorer2::ByteIO::RdI32LE;
using ::Explorer2::ByteIO::RdF32LE;
using ::Explorer2::ByteIO::RdF64LE;
using ::Explorer2::ByteIO::RdU16BE;
using ::Explorer2::ByteIO::RdI16BE;
using ::Explorer2::ByteIO::RdU32BE;

} // namespace BspGeoDetail

} // namespace Formats
