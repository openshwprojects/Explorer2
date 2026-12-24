#pragma once
// CadAxisCommon.h — Axis conversion and coordinate checks for DWG and DXF
// Part of MeshFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DwgDxfDetail {

using ::Explorer2::ByteIO::RdU16LE;
using ::Explorer2::ByteIO::RdI16LE;
using ::Explorer2::ByteIO::RdU32LE;
using ::Explorer2::ByteIO::RdI32LE;
using ::Explorer2::ByteIO::RdU64LE;
using ::Explorer2::ByteIO::RdF64LE;
using ::Explorer2::ByteIO::RdU16BE;

inline Vec3f CadZUpToYUp(double x, double y, double z) {
    return { static_cast<float>(x), static_cast<float>(z), static_cast<float>(-y) };
}

inline bool ValidCadPt(double x, double y, double z) {
    return std::isfinite(x) && std::isfinite(y) && std::isfinite(z) &&
           std::fabs(x) < 1e9 && std::fabs(y) < 1e9 && std::fabs(z) < 1e9;
}

} // namespace DwgDxfDetail

} // namespace Formats
