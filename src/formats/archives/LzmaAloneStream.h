#pragma once
// LzmaAloneStream.h — LZMA "alone" files of LZMA Utils and xz (.lzma, and the tarballs .tlz / .tar.lzma):
// a 13-byte header (properties, dictionary size, unpacked size or -1 for "until the end marker") and one
// LZMA1 stream.
#include "../common/ArchiveFormatCommon.h"

namespace Explorer2::Formats {

// The format has no magic number, so the header has to make sense: the properties byte, a dictionary of
// 2^n or 2^n + 2^(n-1) bytes as every encoder writes it, a believable size, and the zero byte every range
// coder stream starts with.
inline bool IsLzmaAloneStream(const uint8_t* data, size_t size) {
    if (!data || size < 13u + 5u) return false;
    if (data[0] >= 9u * 5u * 5u) return false;
    const uint32_t dict = ByteIO::RdU32LE(data + 1);
    bool dictOk = (dict == 0xFFFFFFFFu);
    for (uint32_t n = 12; n <= 31 && !dictOk; ++n) {
        const uint32_t pow2 = 1u << n;
        dictOk = (dict == pow2) || (n < 31 && dict == pow2 + (pow2 >> 1));
    }
    if (!dictOk) return false;
    const uint64_t unpacked = ByteIO::RdU64LE(data + 5);
    if (unpacked != 0xFFFFFFFFFFFFFFFFULL && unpacked > (1ULL << 40)) return false;
    return data[13] == 0u;
}

inline bool DecompressLzmaAloneStream(const uint8_t* data, size_t size, std::vector<uint8_t>& out,
                                      size_t maxOut = 128u * 1024u * 1024u) {
    out.clear();
    if (!IsLzmaAloneStream(data, size)) return false;
    const uint32_t dict = ByteIO::RdU32LE(data + 1);
    const uint64_t unpacked = ByteIO::RdU64LE(data + 5);
    const bool sizeKnown = (unpacked != 0xFFFFFFFFFFFFFFFFULL);
    if (sizeKnown && unpacked > maxOut) return false;
    if (sizeKnown && unpacked == 0) return true;
    return StreamCodecs::DecompressLzma1(data[0], dict, data + 13, size - 13, out, sizeKnown ? unpacked : 0,
                                         sizeKnown, maxOut);
}

} // namespace Explorer2::Formats
