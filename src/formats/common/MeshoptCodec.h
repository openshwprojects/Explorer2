#pragma once
// MeshoptCodec.h — meshoptimizer (EXT_meshopt_compression): attribute, triangle and index streams and the filters
// Part of MeshFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

// ============================================================================
// Khronos EXT_meshopt_compression (v0) & KHR_meshopt_compression (v1) Decoder
// ============================================================================
namespace MeshoptCodec {

inline uint8_t  Unzigzag8(uint8_t v)   { return static_cast<uint8_t>(static_cast<uint8_t>(0u - (v & 1u)) ^ (v >> 1)); }
inline uint16_t Unzigzag16(uint16_t v) { return static_cast<uint16_t>(static_cast<uint16_t>(0u - (v & 1u)) ^ (v >> 1)); }
inline uint32_t Unzigzag32(uint32_t v) { return (0u - (v & 1u)) ^ (v >> 1); }
inline uint32_t Rotate32(uint32_t v, int r) { return (v << r) | (v >> ((32 - r) & 31)); }

// Exact scalar decodeBytesGroup from meshoptimizer vertexcodec.cpp (handles 0/1/2/4/8-bit groups + sentinel escape bytes!)
inline const uint8_t* DecodeBytesGroup(const uint8_t* data, uint8_t* out, int bits) {
    if (bits == 0) {
        std::memset(out, 0, 16);
        return data;
    }
    if (bits == 8) {
        std::memcpy(out, data, 16);
        return data + 16;
    }
    if (bits == 1) {
        const uint8_t* dataVar = data + 2;
        for (int b = 0; b < 2; ++b) {
            uint8_t byte = *data++;
            byte = static_cast<uint8_t>(((static_cast<uint64_t>(byte) * 0x80200802ULL) & 0x0884422110ULL) * 0x0101010101ULL >> 32);
            for (int k = 0; k < 8; ++k) {
                uint8_t enc = byte >> 7;
                byte = static_cast<uint8_t>(byte << 1);
                uint8_t encv = *dataVar;
                *out++ = (enc == 1u) ? encv : enc;
                dataVar += (enc == 1u) ? 1 : 0;
            }
        }
        return dataVar;
    }
    if (bits == 2) {
        const uint8_t* dataVar = data + 4;
        for (int b = 0; b < 4; ++b) {
            uint8_t byte = *data++;
            for (int k = 0; k < 4; ++k) {
                uint8_t enc = byte >> 6;
                byte = static_cast<uint8_t>(byte << 2);
                uint8_t encv = *dataVar;
                *out++ = (enc == 3u) ? encv : enc;
                dataVar += (enc == 3u) ? 1 : 0;
            }
        }
        return dataVar;
    }
    // bits == 4
    const uint8_t* dataVar = data + 8;
    for (int b = 0; b < 8; ++b) {
        uint8_t byte = *data++;
        for (int k = 0; k < 2; ++k) {
            uint8_t enc = byte >> 4;
            byte = static_cast<uint8_t>(byte << 4);
            uint8_t encv = *dataVar;
            *out++ = (enc == 15u) ? encv : enc;
            dataVar += (enc == 15u) ? 1 : 0;
        }
    }
    return dataVar;
}

inline const uint8_t* DecodeBytesStream(
    const uint8_t* data,
    const uint8_t* dataEnd,
    uint8_t* buffer,
    size_t bufferSizeAligned,
    const int* bitsTable)
{
    constexpr size_t kByteGroupSize = 16;
    constexpr size_t kByteGroupDecodeLimit = 24;
    size_t groups = bufferSizeAligned / kByteGroupSize;
    size_t headerSize = (groups + 3u) / 4u;
    if (static_cast<size_t>(dataEnd - data) < headerSize) return nullptr;

    const uint8_t* header = data;
    data += headerSize;
    for (size_t g = 0; g < groups; ++g) {
        if (static_cast<size_t>(dataEnd - data) < kByteGroupDecodeLimit) return nullptr;
        int bitsk = (header[g >> 2] >> ((g & 3u) * 2u)) & 3;
        data = DecodeBytesGroup(data, buffer + g * kByteGroupSize, bitsTable[bitsk]);
    }
    return data;
}

template <typename T, bool XorMode>
inline void DecodeDeltas4(
    const uint8_t* buffer,
    size_t laneStride,
    uint8_t* dst,
    size_t vertexCount,
    size_t vertexSize,
    const uint8_t* lastVertex,
    int rot)
{
    for (size_t k = 0; k < 4u; k += sizeof(T)) {
        size_t vertexOffset = k;
        T p = lastVertex[0];
        for (size_t j = 1; j < sizeof(T); ++j) {
            p = static_cast<T>(p | (static_cast<T>(lastVertex[j]) << (8u * j)));
        }
        for (size_t i = 0; i < vertexCount; ++i) {
            T v = buffer[i];
            for (size_t j = 1; j < sizeof(T); ++j) {
                v = static_cast<T>(v | (static_cast<T>(buffer[i + laneStride * j]) << (8u * j)));
            }
            if constexpr (XorMode) {
                v = static_cast<T>(Rotate32(static_cast<uint32_t>(v), rot) ^ p);
            } else if constexpr (sizeof(T) == 1) {
                v = static_cast<T>(Unzigzag8(static_cast<uint8_t>(v)) + p);
            } else if constexpr (sizeof(T) == 2) {
                v = static_cast<T>(Unzigzag16(static_cast<uint16_t>(v)) + p);
            } else {
                v = static_cast<T>(Unzigzag32(static_cast<uint32_t>(v)) + p);
            }
            for (size_t j = 0; j < sizeof(T); ++j) {
                dst[vertexOffset + j] = static_cast<uint8_t>(v >> (j * 8u));
            }
            p = v;
            vertexOffset += vertexSize;
        }
        buffer += laneStride * sizeof(T);
        lastVertex += sizeof(T);
    }
}

inline bool DecodeMeshoptAttributes(
    const uint8_t* src,
    size_t srcSize,
    size_t count,
    size_t stride,
    std::vector<uint8_t>& dst)
{
    if (!src || srcSize < 1 || count == 0 || stride == 0 || stride > 256 || (stride % 4u) != 0u) return false;
    if ((src[0] & 0xF0u) != 0xA0u) return false;
    int version = src[0] & 0x0Fu;
    if (version > 1) return false;

    const size_t tailSize = stride + (version == 0 ? 0u : (stride / 4u));
    const size_t tailSizeMin = (version == 0) ? 32u : 24u;
    const size_t tailSizePad = std::max(tailSize, tailSizeMin);
    if (srcSize - 1u < tailSizePad) return false;

    const uint8_t* data = src + 1;
    const uint8_t* dataEnd = src + srcSize;
    const uint8_t* tail = dataEnd - tailSize;

    uint8_t lastVertex[256] = {};
    std::memcpy(lastVertex, tail, stride);
    const uint8_t* channels = (version == 0) ? nullptr : (tail + stride);

    size_t vertexBlockSize = (8192u / stride) & ~size_t(15);
    vertexBlockSize = std::clamp<size_t>(vertexBlockSize, 16u, 256u);

    static constexpr int kBitsV0[4] = { 0, 2, 4, 8 };
    static constexpr int kBitsV1[5] = { 0, 1, 2, 4, 8 };

    dst.assign(count * stride, 0u);
    uint8_t buffer[256 * 4] = {};

    size_t vertexOffset = 0;
    while (vertexOffset < count) {
        size_t blockSize = (vertexOffset + vertexBlockSize <= count) ? vertexBlockSize : (count - vertexOffset);
        size_t blockSizeAligned = (blockSize + 15u) & ~size_t(15);
        size_t controlSize = (version == 0) ? 0u : (stride / 4u);
        if (static_cast<size_t>(dataEnd - data) < controlSize) return false;
        const uint8_t* control = data;
        data += controlSize;

        uint8_t* blockDst = dst.data() + vertexOffset * stride;

        for (size_t k = 0; k < stride; k += 4u) {
            uint8_t ctrlByte = (version == 0) ? 0u : control[k / 4u];
            for (size_t j = 0; j < 4u; ++j) {
                int ctrl = (ctrlByte >> (j * 2u)) & 3;
                uint8_t* lane = buffer + j * blockSizeAligned;
                if (ctrl == 3) {
                    if (static_cast<size_t>(dataEnd - data) < blockSize) return false;
                    std::memcpy(lane, data, blockSize);
                    data += blockSize;
                } else if (ctrl == 2) {
                    std::memset(lane, 0, blockSize);
                } else {
                    data = DecodeBytesStream(data, dataEnd, lane, blockSizeAligned, (version == 0) ? kBitsV0 : (kBitsV1 + ctrl));
                    if (!data) return false;
                }
            }

            int ch = (version == 0) ? 0 : channels[k / 4u];
            switch (ch & 3) {
                case 0:
                    DecodeDeltas4<uint8_t, false>(buffer, blockSizeAligned, blockDst + k, blockSize, stride, lastVertex + k, 0);
                    break;
                case 1:
                    DecodeDeltas4<uint16_t, false>(buffer, blockSizeAligned, blockDst + k, blockSize, stride, lastVertex + k, 0);
                    break;
                case 2:
                    DecodeDeltas4<uint32_t, true>(buffer, blockSizeAligned, blockDst + k, blockSize, stride, lastVertex + k, (32 - (ch >> 4)) & 31);
                    break;
                default:
                    return false;
            }
        }
        std::memcpy(lastVertex, blockDst + (blockSize - 1u) * stride, stride);
        vertexOffset += blockSize;
    }

    return static_cast<size_t>(dataEnd - data) == tailSizePad;
}

template <typename T>
inline void ApplyMeshoptFilterOctahedral(uint8_t* raw, size_t count) {
    const float maxVal = static_cast<float>((1 << (sizeof(T) * 8 - 1)) - 1);
    for (size_t i = 0; i < count; ++i) {
        T elem[4];
        std::memcpy(elem, raw + i * 4u * sizeof(T), sizeof(elem));
        float x = static_cast<float>(elem[0]);
        float y = static_cast<float>(elem[1]);
        float z = static_cast<float>(elem[2]) - std::fabs(x) - std::fabs(y);
        float t = (z >= 0.0f) ? 0.0f : z;
        x += (x >= 0.0f) ? t : -t;
        y += (y >= 0.0f) ? t : -t;
        float l = std::sqrt(x * x + y * y + z * z);
        float s = (l > 0.0f) ? (maxVal / l) : 0.0f;
        elem[0] = static_cast<T>(static_cast<int>(x * s + (x >= 0.0f ? 0.5f : -0.5f)));
        elem[1] = static_cast<T>(static_cast<int>(y * s + (y >= 0.0f ? 0.5f : -0.5f)));
        elem[2] = static_cast<T>(static_cast<int>(z * s + (z >= 0.0f ? 0.5f : -0.5f)));
        std::memcpy(raw + i * 4u * sizeof(T), elem, sizeof(elem));
    }
}

inline void ApplyMeshoptFilterQuaternion(uint8_t* raw, size_t count) {
    const float scale = 32767.0f / std::sqrt(2.0f);
    for (size_t i = 0; i < count; ++i) {
        int16_t elem[4];
        std::memcpy(elem, raw + i * 8u, 8);
        int sf = elem[3] | 3;
        float s = static_cast<float>(sf);
        float x = static_cast<float>(elem[0]);
        float y = static_cast<float>(elem[1]);
        float z = static_cast<float>(elem[2]);
        float ww = s * s * 2.0f - x * x - y * y - z * z;
        float w = std::sqrt(ww >= 0.0f ? ww : 0.0f);
        float ss = (s != 0.0f) ? (scale / s) : 0.0f;
        int xf = static_cast<int>(x * ss + (x >= 0.0f ? 0.5f : -0.5f));
        int yf = static_cast<int>(y * ss + (y >= 0.0f ? 0.5f : -0.5f));
        int zf = static_cast<int>(z * ss + (z >= 0.0f ? 0.5f : -0.5f));
        int wf = static_cast<int>(w * ss + 0.5f);
        int qc = elem[3] & 3;
        int16_t out[4];
        out[(qc + 1) & 3] = static_cast<int16_t>(xf);
        out[(qc + 2) & 3] = static_cast<int16_t>(yf);
        out[(qc + 3) & 3] = static_cast<int16_t>(zf);
        out[(qc + 0) & 3] = static_cast<int16_t>(wf);
        std::memcpy(raw + i * 8u, out, 8);
    }
}

inline void ApplyMeshoptFilterExponential(uint8_t* data, size_t count, size_t stride) {
    size_t totalWords = (count * stride) / 4u;
    for (size_t i = 0; i < totalWords; ++i) {
        int32_t v = 0;
        std::memcpy(&v, data + i * 4u, 4);
        int32_t exp = v >> 24;
        int32_t mant = (v << 8) >> 8;
        float f = std::ldexp(static_cast<float>(mant), exp);
        std::memcpy(data + i * 4u, &f, 4);
    }
}

template <typename ST, typename T>
inline void ApplyMeshoptFilterColor(uint8_t* raw, size_t count) {
    const float maxVal = static_cast<float>((1 << (sizeof(T) * 8)) - 1);
    for (size_t i = 0; i < count; ++i) {
        T elem[4];
        std::memcpy(elem, raw + i * 4u * sizeof(T), sizeof(elem));
        int as = elem[3];
        as |= as >> 1; as |= as >> 2; as |= as >> 4; as |= as >> 8;
        int y = elem[0], co = static_cast<ST>(elem[1]), cg = static_cast<ST>(elem[2]);
        int r = y + co - cg;
        int g = y + cg;
        int b = y - co - cg;
        int a = ((static_cast<int>(elem[3]) << 1) & as) | (static_cast<int>(elem[3]) & 1);
        float ss = (as > 0) ? (maxVal / static_cast<float>(as)) : 0.0f;
        elem[0] = static_cast<T>(static_cast<int>(static_cast<float>(r) * ss + 0.5f));
        elem[1] = static_cast<T>(static_cast<int>(static_cast<float>(g) * ss + 0.5f));
        elem[2] = static_cast<T>(static_cast<int>(static_cast<float>(b) * ss + 0.5f));
        elem[3] = static_cast<T>(static_cast<int>(static_cast<float>(a) * ss + 0.5f));
        std::memcpy(raw + i * 4u * sizeof(T), elem, sizeof(elem));
    }
}

inline bool ReadMeshoptVByte(const uint8_t*& p, const uint8_t* end, uint32_t& out) {
    out = 0;
    uint32_t shift = 0;
    for (int i = 0; i < 5; ++i) {
        if (p >= end) return false;
        uint8_t b = *p++;
        out |= static_cast<uint32_t>(b & 0x7Fu) << shift;
        if ((b & 0x80u) == 0u) return true;
        shift += 7;
    }
    return false;
}

inline bool DecodeMeshoptTriangles(
    const uint8_t* src,
    size_t srcSize,
    size_t indexCount,
    size_t indexSize,
    std::vector<uint8_t>& dst)
{
    if (!src || (indexCount % 3u) != 0u || (indexSize != 2u && indexSize != 4u)) return false;
    if (srcSize < 1u + (indexCount / 3u) + 16u) return false;
    if ((src[0] & 0xF0u) != 0xE0u) return false;
    uint8_t version = src[0] & 0x0Fu;
    if (version > 1u) return false;

    size_t triCount = indexCount / 3u;
    const uint8_t* code = src + 1;
    const uint8_t* data = code + triCount;
    const uint8_t* dataSafeEnd = src + srcSize - 16u;
    const uint8_t* streamEnd   = src + srcSize;
    const uint8_t* codeauxTable = dataSafeEnd;

    int fecmax = (version >= 1u) ? 13 : 15;
    if (version == 0u && (codeauxTable[14] != 0u || codeauxTable[15] != 0u)) return false;

    uint32_t edgefifo[16][2] = {};
    uint32_t vertexfifo[16] = {};
    size_t edgefifoOffset = 0;
    size_t vertexfifoOffset = 0;
    uint32_t next = 0;
    uint32_t last = 0;

    auto pushEdgeFifo = [&](uint32_t a, uint32_t b) {
        edgefifo[edgefifoOffset][0] = a;
        edgefifo[edgefifoOffset][1] = b;
        edgefifoOffset = (edgefifoOffset + 1u) & 15u;
    };
    auto pushVertexFifo = [&](uint32_t v, bool cond = true) {
        vertexfifo[vertexfifoOffset] = v;
        if (cond) vertexfifoOffset = (vertexfifoOffset + 1u) & 15u;
    };
    auto decodeIndexDelta = [&](uint32_t& outIdx) -> bool {
        uint32_t v = 0;
        if (!ReadMeshoptVByte(data, streamEnd, v)) return false;
        uint32_t d = Unzigzag32(v);
        last += d;
        outIdx = last;
        return true;
    };

    dst.resize(indexCount * indexSize);
    auto writeIdx = [&](size_t slot, uint32_t val) {
        if (indexSize == 2u) {
            uint16_t v16 = static_cast<uint16_t>(val);
            std::memcpy(dst.data() + slot * 2u, &v16, 2);
        } else {
            std::memcpy(dst.data() + slot * 4u, &val, 4);
        }
    };

    for (size_t i = 0; i < triCount; ++i) {
        uint8_t codetri = code[i];
        if (codetri < 0xF0u) {
            int fe = codetri >> 4;
            uint32_t a = edgefifo[(edgefifoOffset - 1u - static_cast<size_t>(fe)) & 15u][0];
            uint32_t b = edgefifo[(edgefifoOffset - 1u - static_cast<size_t>(fe)) & 15u][1];
            int fec = codetri & 15;
            uint32_t c = 0;

            if (fec < fecmax) {
                c = (fec == 0) ? next : vertexfifo[(vertexfifoOffset - 1u - static_cast<size_t>(fec)) & 15u];
                bool fec0 = (fec == 0);
                next += fec0 ? 1u : 0u;
                pushVertexFifo(c, fec0);
            } else {
                if (data > dataSafeEnd) return false;
                if (fec != 15) {
                    c = last + static_cast<uint32_t>(fec * 2 - 27);
                    last = c;
                } else {
                    if (!decodeIndexDelta(c)) return false;
                }
                pushVertexFifo(c);
            }
            pushEdgeFifo(c, b);
            pushEdgeFifo(a, c);
            writeIdx(i * 3u + 0, a);
            writeIdx(i * 3u + 1, b);
            writeIdx(i * 3u + 2, c);
        } else {
            if (codetri < 0xFEu) {
                uint8_t aux = codeauxTable[codetri & 15u];
                int feb = aux >> 4;
                int fec = aux & 15;
                uint32_t a = next++;

                uint32_t b = (feb == 0) ? next : vertexfifo[(vertexfifoOffset - static_cast<size_t>(feb)) & 15u];
                bool feb0 = (feb == 0);
                next += feb0 ? 1u : 0u;

                uint32_t c = (fec == 0) ? next : vertexfifo[(vertexfifoOffset - static_cast<size_t>(fec)) & 15u];
                bool fec0 = (fec == 0);
                next += fec0 ? 1u : 0u;

                pushVertexFifo(a);
                pushVertexFifo(b, feb0);
                pushVertexFifo(c, fec0);
                pushEdgeFifo(b, a);
                pushEdgeFifo(c, b);
                pushEdgeFifo(a, c);
                writeIdx(i * 3u + 0, a);
                writeIdx(i * 3u + 1, b);
                writeIdx(i * 3u + 2, c);
            } else {
                if (data > dataSafeEnd) return false;
                uint8_t extra = *data++;
                int fea = (codetri == 0xFEu) ? 0 : 15;
                int feb = extra >> 4;
                int fec = extra & 15;
                if (extra == 0u) next = 0u; // v1 reset code!

                uint32_t a = (fea == 0) ? next++ : 0u;
                uint32_t b = (feb == 0) ? next++ : vertexfifo[(vertexfifoOffset - static_cast<size_t>(feb)) & 15u];
                uint32_t c = (fec == 0) ? next++ : vertexfifo[(vertexfifoOffset - static_cast<size_t>(fec)) & 15u];

                if (fea == 15 && !decodeIndexDelta(a)) return false;
                if (feb == 15 && !decodeIndexDelta(b)) return false;
                if (fec == 15 && !decodeIndexDelta(c)) return false;

                pushVertexFifo(a);
                pushVertexFifo(b, feb == 0 || feb == 15);
                pushVertexFifo(c, fec == 0 || fec == 15);
                pushEdgeFifo(b, a);
                pushEdgeFifo(c, b);
                pushEdgeFifo(a, c);
                writeIdx(i * 3u + 0, a);
                writeIdx(i * 3u + 1, b);
                writeIdx(i * 3u + 2, c);
            }
        }
    }
    return data == dataSafeEnd;
}

// Meshopt INDICES (0xD0 / 0xD1): dual-baseline VByte zigzag delta index sequence (meshopt_decodeIndexSequence)
inline bool DecodeMeshoptIndices(
    const uint8_t* src,
    size_t srcSize,
    size_t indexCount,
    size_t indexSize,
    std::vector<uint8_t>& dst)
{
    if (!src || (indexSize != 2u && indexSize != 4u)) return false;
    if (srcSize < 1u + indexCount + 4u) return false;
    if ((src[0] & 0xF0u) != 0xD0u) return false;
    uint8_t version = src[0] & 0x0Fu;
    if (version > 1u) return false;

    const uint8_t* data = src + 1;
    const uint8_t* dataSafeEnd = src + srcSize - 4u;
    const uint8_t* streamEnd   = src + srcSize;
    uint32_t last[2] = { 0u, 0u };

    dst.resize(indexCount * indexSize);
    for (size_t i = 0; i < indexCount; ++i) {
        if (data >= dataSafeEnd) return false;
        uint32_t v = 0;
        if (!ReadMeshoptVByte(data, streamEnd, v)) return false;
        uint32_t current = v & 1u;
        v >>= 1;
        uint32_t d = Unzigzag32(v);
        uint32_t index = last[current] + d;
        last[current] = index;

        if (indexSize == 2u) {
            uint16_t v16 = static_cast<uint16_t>(index);
            std::memcpy(dst.data() + i * 2u, &v16, 2);
        } else {
            std::memcpy(dst.data() + i * 4u, &index, 4);
        }
    }
    return data == dataSafeEnd;
}

} // namespace MeshoptCodec

E2_DRACO_NOINLINE inline bool DecodeMeshoptBufferView(
    const uint8_t* src,
    size_t srcSize,
    size_t count,
    size_t byteStride,
    std::string_view mode,
    std::string_view filter,
    std::vector<uint8_t>& outDecoded)
{
    outDecoded.clear();
    if (!src || srcSize == 0 || count == 0 || byteStride == 0) return false;
    if (count > 16000000u || byteStride > 256u || count * byteStride > 256ULL * 1024ULL * 1024ULL) return false;

    if (mode == "ATTRIBUTES") {
        if (!MeshoptCodec::DecodeMeshoptAttributes(src, srcSize, count, byteStride, outDecoded)) return false;
        if (filter.empty() || filter == "NONE") {
            return true;
        }
        if (filter == "OCTAHEDRAL") {
            if (byteStride == 4u) MeshoptCodec::ApplyMeshoptFilterOctahedral<int8_t>(outDecoded.data(), count);
            else if (byteStride == 8u) MeshoptCodec::ApplyMeshoptFilterOctahedral<int16_t>(outDecoded.data(), count);
            else return false;
            return true;
        }
        if (filter == "QUATERNION") {
            if (byteStride != 8u) return false;
            MeshoptCodec::ApplyMeshoptFilterQuaternion(outDecoded.data(), count);
            return true;
        }
        if (filter == "EXPONENTIAL") {
            if ((byteStride % 4u) != 0u) return false;
            MeshoptCodec::ApplyMeshoptFilterExponential(outDecoded.data(), count, byteStride);
            return true;
        }
        if (filter == "COLOR") {
            if (byteStride == 4u) MeshoptCodec::ApplyMeshoptFilterColor<int8_t, uint8_t>(outDecoded.data(), count);
            else if (byteStride == 8u) MeshoptCodec::ApplyMeshoptFilterColor<int16_t, uint16_t>(outDecoded.data(), count);
            else return false;
            return true;
        }
        return false;
    }
    if (mode == "TRIANGLES") {
        return MeshoptCodec::DecodeMeshoptTriangles(src, srcSize, count, byteStride, outDecoded);
    }
    if (mode == "INDICES") {
        return MeshoptCodec::DecodeMeshoptIndices(src, srcSize, count, byteStride, outDecoded);
    }
    return false;
}

} // namespace Formats
