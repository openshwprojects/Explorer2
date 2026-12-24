#pragma once
// MmdCommon.h — MikuMikuDance: axes and PMX variable-size indices
// Part of MeshFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace MmdDetail {

inline Vec3f MmdToViewport(float x, float y, float z) {
    // MMD uses left-handed Y-up (+Z away from viewer); mirror Z for Explorer2's right-handed Y-up camera
    return { x, y, -z };
}

inline bool ReadPmxVarIndex(const uint8_t* data, size_t size, size_t& pos, uint8_t idxSize, bool isVertexUnsigned, int32_t& outIdx) {
    if (pos + idxSize > size) return false;
    if (idxSize == 1) {
        if (isVertexUnsigned) outIdx = static_cast<int32_t>(data[pos]);
        else outIdx = static_cast<int32_t>(static_cast<int8_t>(data[pos]));
        pos += 1;
        return true;
    }
    if (idxSize == 2) {
        if (isVertexUnsigned) {
            uint16_t u = 0;
            std::memcpy(&u, data + pos, 2);
            outIdx = static_cast<int32_t>(u);
        } else {
            int16_t s = 0;
            std::memcpy(&s, data + pos, 2);
            outIdx = static_cast<int32_t>(s);
        }
        pos += 2;
        return true;
    }
    if (idxSize == 4) {
        int32_t s = 0;
        std::memcpy(&s, data + pos, 4);
        outIdx = s;
        pos += 4;
        return true;
    }
    return false;
}

} // namespace MmdDetail

} // namespace Formats
