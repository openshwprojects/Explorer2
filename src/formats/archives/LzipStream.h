#pragma once
// LzipStream.h — lzip files (.lz, and the tarball .tar.lz): one or more members, each "LZIP", a version byte,
// a coded dictionary size, an LZMA1 stream that ends with a marker, and a trailer of CRC-32, data size and
// member size. The CRC and the size of every member are checked.
#include "../common/ArchiveFormatCommon.h"
#include "../../Crc32.h"

namespace Explorer2::Formats {

inline bool IsLzipStream(const uint8_t* data, size_t size) {
    return data && size >= 6u + 20u && std::memcmp(data, "LZIP", 4) == 0 && data[4] == 1u;
}

inline bool DecompressLzipStream(const uint8_t* data, size_t size, std::vector<uint8_t>& out,
                                 size_t maxOut = 128u * 1024u * 1024u) {
    out.clear();
    if (!IsLzipStream(data, size)) return false;

    // The members are found from the end of the file: every trailer ends with the size of its member
    struct Member { size_t start; size_t size; uint64_t dataSize; uint32_t crc; };
    std::vector<Member> members;
    size_t end = size;
    while (end > 0) {
        if (end < 26u || members.size() >= 65536u) return false;
        const uint64_t memberSize = ByteIO::RdU64LE(data + end - 8);
        if (memberSize < 26u || memberSize > end) return false;
        const size_t start = end - static_cast<size_t>(memberSize);
        if (std::memcmp(data + start, "LZIP", 4) != 0 || data[start + 4] != 1u) return false;
        members.push_back({ start, static_cast<size_t>(memberSize), ByteIO::RdU64LE(data + end - 16),
                            ByteIO::RdU32LE(data + end - 20) });
        end = start;
    }

    for (auto it = members.rbegin(); it != members.rend(); ++it) {
        const uint8_t coded = data[it->start + 5];
        const uint32_t log2Base = coded & 0x1Fu;
        if (log2Base < 12u || log2Base > 29u) return false;
        const uint32_t base = 1u << log2Base;
        const uint32_t dict = base - (base / 16u) * ((coded >> 5) & 7u);
        if (it->dataSize > maxOut || it->dataSize > maxOut - out.size()) return false;

        std::vector<uint8_t> part;
        if (it->dataSize > 0) {
            // lc = 3, lp = 0, pb = 2 always; the stream ends with a marker, its size is in the trailer
            if (!StreamCodecs::DecompressLzma1(0x5Du, dict, data + it->start + 6, it->size - 26u, part, 0,
                                               /*hasKnownSize=*/false, maxOut)) {
                return false;
            }
        }
        if (part.size() != it->dataSize || Checksum::Crc32(part.data(), part.size()) != it->crc) return false;
        out.insert(out.end(), part.begin(), part.end());
    }
    return true;
}

} // namespace Explorer2::Formats
