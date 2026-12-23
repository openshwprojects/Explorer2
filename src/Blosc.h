#pragma once
// Blosc.h - the Blosc 1 container (c-blosc): a 16-byte header, the start of every block, and in each block one packed
// stream, or one for each byte of a value. Packers: BloscLZ, LZ4, Snappy, zlib and Zstandard; byte and bit shuffling are
// undone. Used by OpenVDB and HDF5 files.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "Lz4Block.h"
#include "StreamCodecs.h"
#include "ZipDeflate.h"

namespace Explorer2::Blosc {

// BloscLZ, a relative of FastLZ. Fills exactly `outSize` bytes or fails.
inline bool UnpackBloscLz(const uint8_t* src, size_t size, uint8_t* out, size_t outSize) {
    if (size == 0) return outSize == 0;
    size_t p = 0, o = 0;
    uint32_t ctrl = src[p++] & 31u;
    for (;;) {
        if (ctrl >= 32u) {
            size_t length = (ctrl >> 5) - 1u;
            size_t distance = static_cast<size_t>(ctrl & 31u) << 8;
            uint8_t code = 0;
            if (length == 6u) {
                do {
                    if (p >= size) return false;
                    code = src[p++];
                    length += code;
                } while (code == 255u);
            }
            if (p >= size) return false;
            code = src[p++];
            if (code == 255u && distance == (31u << 8)) {      // a far match: 16 more bits
                if (size - p < 2) return false;
                distance = (static_cast<size_t>(src[p]) << 8 | src[p + 1]) + 8191u;
                p += 2;
            } else {
                distance += code;
            }
            length += 3u;
            distance += 1u;
            if (distance > o || length > outSize - o) return false;
            for (size_t i = 0; i < length; ++i, ++o) out[o] = out[o - distance];
        } else {
            const size_t length = ctrl + 1u;
            if (length > size - p || length > outSize - o) return false;
            std::memcpy(out + o, src + p, length);
            p += length;
            o += length;
        }
        if (p >= size) return o == outSize;
        ctrl = src[p++];
    }
}

inline bool UnpackStream(uint32_t packer, const uint8_t* src, size_t size, uint8_t* out, size_t outSize, std::vector<uint8_t>& work) {
    if (packer == 0u) return UnpackBloscLz(src, size, out, outSize);
    work.clear();
    bool ok = false;
    switch (packer) {
        case 1: ok = Lz4::DecodeBlockAppend(src, size, work, 0, outSize); break;
        case 2: ok = StreamCodecs::SnappyDecompress(src, size, work, outSize); break;
        case 3: ok = ZipDeflate::InflateZlib(src, size, work, outSize); break;
        case 4: ok = StreamCodecs::DecompressZstdFrame(src, size, work, outSize); break;
        default: return false;
    }
    if (!ok || work.size() != outSize) return false;
    std::memcpy(out, work.data(), outSize);
    return true;
}

// Shuffled data has the first byte of every value, then the second of every value, and so on.
inline void UndoByteShuffle(const uint8_t* src, uint8_t* out, size_t size, size_t valueSize) {
    const size_t count = size / valueSize;
    for (size_t b = 0; b < valueSize; ++b) {
        const uint8_t* from = src + b * count;
        for (size_t i = 0; i < count; ++i) out[i * valueSize + b] = from[i];
    }
    std::memcpy(out + count * valueSize, src + count * valueSize, size - count * valueSize);
}

// The same with single bits, for as many values as fill whole bytes; the rest is stored plainly.
inline void UndoBitShuffle(const uint8_t* src, uint8_t* out, size_t size, size_t valueSize) {
    const size_t count = size / valueSize / 8u * 8u;
    std::memset(out, 0, count * valueSize);
    for (size_t bit = 0; bit < valueSize * 8u; ++bit) {
        const uint8_t* from = src + bit * (count / 8u);
        for (size_t i = 0; i < count; ++i) {
            out[i * valueSize + bit / 8u] |= static_cast<uint8_t>(((from[i >> 3] >> (i & 7u)) & 1u) << (bit & 7u));
        }
    }
    std::memcpy(out + count * valueSize, src + count * valueSize, size - count * valueSize);
}

// Unpacks one container; `out` gets exactly the size its header states, which must not be over `maxOut`.
inline bool Decompress(const uint8_t* src, size_t size, std::vector<uint8_t>& out, size_t maxOut) {
    out.clear();
    if (!src || size < 16u) return false;
    const auto rd32 = [&](size_t at) {
        return static_cast<uint32_t>(src[at]) | static_cast<uint32_t>(src[at + 1]) << 8 | static_cast<uint32_t>(src[at + 2]) << 16 |
               static_cast<uint32_t>(src[at + 3]) << 24;
    };
    const uint32_t flags = src[2];
    const size_t valueSize = src[3] != 0 ? src[3] : 1u;
    const size_t total = rd32(4), blockSize = rd32(8), packedSize = rd32(12);
    if (src[0] == 0 || src[0] > 2 || total > maxOut || packedSize > size || packedSize < 16u) return false;
    size = packedSize;
    if (total == 0) return true;
    if ((flags & 2u) != 0u) {                                  // stored as it is
        if (size - 16u < total) return false;
        out.assign(src + 16, src + 16 + total);
        return true;
    }
    if (blockSize == 0 || blockSize > total) return false;
    const size_t blocks = (total + blockSize - 1u) / blockSize;
    if ((size - 16u) / 4u < blocks) return false;

    out.resize(total);
    std::vector<uint8_t> plain(blockSize), work;
    for (size_t b = 0; b < blocks; ++b) {
        const size_t length = std::min(blockSize, total - b * blockSize);
        const bool shuffled = valueSize > 1u && (flags & 5u) != 0u;
        uint8_t* target = shuffled ? plain.data() : out.data() + b * blockSize;
        const auto unpackBlock = [&](size_t streams) {
            size_t at = rd32(16u + b * 4u);
            const size_t part = length / streams;
            for (size_t s = 0; s < streams; ++s) {
                if (at > size || size - at < 4u) return false;
                const size_t packed = rd32(at);
                at += 4u;
                if (packed > size - at) return false;
                if (packed == part) std::memcpy(target + s * part, src + at, part);
                else if (!UnpackStream(flags >> 5, src + at, packed, target + s * part, part, work)) return false;
                at += packed;
            }
            return true;
        };
        const bool split = (flags & 0x10u) == 0u && valueSize <= 16u && blockSize / valueSize >= 128u && length == blockSize &&
                           length % valueSize == 0u;
        if (!unpackBlock(split ? valueSize : 1u)) return false;
        if (shuffled) {
            if ((flags & 1u) != 0u) UndoByteShuffle(plain.data(), out.data() + b * blockSize, length, valueSize);
            else UndoBitShuffle(plain.data(), out.data() + b * blockSize, length, valueSize);
        }
    }
    return true;
}

} // namespace Explorer2::Blosc
