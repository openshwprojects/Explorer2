#pragma once
// UsdAlembicMath.h — Half floats, quaternions and row-vector matrices for USD and Alembic
// Part of MeshFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace UsdAbcDetail {

using DetailScad::Mat4;

inline float HalfToFloat17(uint16_t h) {
    float f = ::Explorer2::ByteIO::HalfToFloat(h);
    return std::isfinite(f) ? f : 0.0f; // this reader maps Inf/NaN halves to 0
}

inline Mat4 QuatToMat4(float w, float x, float y, float z) {
    float n = std::sqrt(w * w + x * x + y * y + z * z);
    if (n < 1e-7f) return Mat4::Identity();
    w /= n; x /= n; y /= n; z /= n;
    Mat4 r;
    r.m[0]  = 1.0f - 2.0f * (y * y + z * z);
    r.m[1]  = 2.0f * (x * y - w * z);
    r.m[2]  = 2.0f * (x * z + w * y);
    r.m[4]  = 2.0f * (x * y + w * z);
    r.m[5]  = 1.0f - 2.0f * (x * x + z * z);
    r.m[6]  = 2.0f * (y * z - w * x);
    r.m[8]  = 2.0f * (x * z - w * y);
    r.m[9]  = 2.0f * (y * z + w * x);
    r.m[10] = 1.0f - 2.0f * (x * x + y * y);
    return r;
}

// Converts USD GfMatrix4d / Alembic M44d row-vector matrix (translation at [12..14]) to column-vector Mat4
inline Mat4 RowVecMatrix16ToMat4(const double d[16]) {
    Mat4 r;
    // Detect whether translation sits in row 3 (d[12..14], standard USD/Alembic row-vector) or col 3 (d[3,7,11])
    bool colVec = (std::fabs(d[12]) < 1e-9 && std::fabs(d[13]) < 1e-9 && std::fabs(d[14]) < 1e-9) &&
                  (std::fabs(d[3]) > 1e-7 || std::fabs(d[7]) > 1e-7 || std::fabs(d[11]) > 1e-7);
    if (colVec) {
        for (int i = 0; i < 16; ++i) r.m[i] = std::isfinite(d[i]) ? static_cast<float>(d[i]) : 0.0f;
    } else {
        for (int row = 0; row < 4; ++row) {
            for (int col = 0; col < 4; ++col) {
                double v = d[col * 4 + row];
                r.m[row * 4 + col] = std::isfinite(v) ? static_cast<float>(v) : 0.0f;
            }
        }
    }
    r.m[12] = 0.0f; r.m[13] = 0.0f; r.m[14] = 0.0f; r.m[15] = 1.0f;
    return r;
}


} // namespace UsdAbcDetail

} // namespace Formats
