#pragma once
// UsdCrateCompression.h — Pixar USD crate: LZ4 blocks and the integer delta / bit-pack coding
// Part of MeshFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailDccScene {

inline bool TfFastDecompress(const uint8_t* comp, size_t compSize, size_t uncompSize, std::vector<uint8_t>& out) {
    out.clear();
    if (compSize == 0 || uncompSize > 128 * 1024 * 1024) return false;
    if (uncompSize == 0) return true;
    out.reserve(uncompSize);

    // TfFastCompression: chunk count byte, then either one LZ4 block or <u32 size><block> per chunk;
    // every chunk is an independent block.
    uint8_t nChunks = comp[0];
    if (nChunks == 0) {
        return ::Explorer2::Lz4::DecodeBlockAppend(comp + 1, compSize - 1, out, 0, uncompSize);
    }

    size_t sp = 1;
    for (uint8_t c = 0; c < nChunks; ++c) {
        if (sp + 4 > compSize) return false;
        uint32_t cSz = RdU32LE(comp + sp);
        sp += 4;
        if (sp + cSz > compSize) return false;
        if (!::Explorer2::Lz4::DecodeBlockAppend(comp + sp, cSz, out, out.size(), uncompSize)) return false;
        sp += cSz;
    }
    return true;
}

// OpenUSD Usd_IntegerCompression::DecompressFromBuffer (common delta + 2-bit codes + int8/int16/int32 deltas)
inline bool UsdDecompressInts32(const uint8_t* comp, size_t compSize, size_t count, std::vector<int32_t>& out) {
    out.clear();
    if (count == 0) return true;
    if (count > 16000000) return false;
    size_t maxWorkingSz = 4 + ((count * 2 + 7) / 8) + count * 4 + 64;
    std::vector<uint8_t> raw;
    if (!TfFastDecompress(comp, compSize, maxWorkingSz, raw)) return false;
    size_t codesBytes = (count * 2 + 7) / 8;
    if (raw.size() < 4 + codesBytes) return false;

    int32_t commonValue = static_cast<int32_t>(RdU32LE(raw.data()));
    const uint8_t* codes = raw.data() + 4;
    size_t vp = 4 + codesBytes;

    out.resize(count);
    int32_t prev = 0;
    for (size_t i = 0; i < count; ++i) {
        uint8_t code = (codes[i >> 2] >> ((i & 3u) * 2u)) & 0x03u;
        int32_t delta = 0;
        if (code == 0) {
            delta = commonValue;
        } else if (code == 1) {
            if (vp + 1 > raw.size()) return false;
            delta = static_cast<int8_t>(raw[vp++]);
        } else if (code == 2) {
            if (vp + 2 > raw.size()) return false;
            delta = static_cast<int16_t>(RdU16LE(raw.data() + vp));
            vp += 2;
        } else {
            if (vp + 4 > raw.size()) return false;
            delta = static_cast<int32_t>(RdU32LE(raw.data() + vp));
            vp += 4;
        }
        prev = static_cast<int32_t>(static_cast<uint32_t>(prev) + static_cast<uint32_t>(delta));
        out[i] = prev;
    }
    return true;
}

} // namespace DetailDccScene
} // namespace Formats
