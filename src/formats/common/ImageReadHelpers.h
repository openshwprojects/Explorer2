#pragma once
// ImageReadHelpers.h — Endian reads, inflate and ZIP entry names for the vector and raw image readers
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailVectorAndRawImg {

inline uint16_t Rd16(const uint8_t* p, bool be) { return ::Explorer2::ByteIO::RdU16(p, be); }

inline uint32_t Rd32(const uint8_t* p, bool be) { return ::Explorer2::ByteIO::RdU32(p, be); }

inline int16_t RdS16(const uint8_t* p, bool be) {
    return static_cast<int16_t>(Rd16(p, be));
}

inline int32_t RdS32(const uint8_t* p, bool be) {
    return static_cast<int32_t>(Rd32(p, be));
}

inline bool CallInflateZlib(const uint8_t* src, size_t srcLen, std::vector<uint8_t>& out, size_t maxOut = 64u * 1024u * 1024u) {
    return ZipDeflate::InflateZlib(src, srcLen, out, maxOut);
}

inline bool CallInflateRawDeflate(const uint8_t* src, size_t srcLen, std::vector<uint8_t>& out, size_t maxOut = 64u * 1024u * 1024u) {
    return ZipDeflate::InflateRaw(src, srcLen, out, maxOut);
}

inline bool InflateZlibOrRaw(const uint8_t* src, size_t srcLen, std::vector<uint8_t>& out, size_t maxOut = 64u * 1024u * 1024u) {
    if (srcLen == 0) return false;
    out.clear();
    if (CallInflateZlib(src, srcLen, out, maxOut) && !out.empty()) return true;
    out.clear();
    if (CallInflateRawDeflate(src, srcLen, out, maxOut) && !out.empty()) return true;
    return false;
}

inline void CollectZipEntriesViaApi(const uint8_t* data, size_t size, std::vector<std::string>& outNames) {
    std::vector<ZipDeflate::ArchiveItemMeta> entries;
    if (ZipDeflate::ListZipEntriesFromMemory(data, size, entries)) {
        for (const auto& item : entries) {
            if (!item.isDirectory && !item.pathInArchive.empty()) {
                outNames.push_back(PathUtils::WideToUtf8(item.pathInArchive));
            }
        }
    }
}

inline void CollectAllZipEntryNames(const uint8_t* data, size_t size, std::vector<std::string>& outNames) {
    outNames.clear();
    CollectZipEntriesViaApi(data, size, outNames);
    if (!outNames.empty()) return;

    // Fallback Central Directory (0x06054B50 -> 0x02014B50) & Local Header (0x04034B50) walker
    if (size >= 22) {
        size_t minSearch = (size > 65557u) ? (size - 65557u) : 0u;
        for (size_t i = size - 22; ; --i) {
            if (DetailLayeredAndHdrImg::RdU32LE(data + i) == 0x06054B50u) {
                uint16_t cdCount = DetailLayeredAndHdrImg::RdU16LE(data + i + 10);
                uint32_t cdOff   = DetailLayeredAndHdrImg::RdU32LE(data + i + 16);
                size_t p = cdOff;
                for (uint16_t c = 0; c < cdCount && p + 46 <= size; ++c) {
                    if (DetailLayeredAndHdrImg::RdU32LE(data + p) != 0x02014B50u) break;
                    uint16_t fnLen = DetailLayeredAndHdrImg::RdU16LE(data + p + 28);
                    uint16_t exLen = DetailLayeredAndHdrImg::RdU16LE(data + p + 30);
                    uint16_t cmLen = DetailLayeredAndHdrImg::RdU16LE(data + p + 32);
                    if (p + 46u + fnLen > size) break;
                    outNames.emplace_back(reinterpret_cast<const char*>(data + p + 46), fnLen);
                    p += 46u + fnLen + exLen + cmLen;
                }
                break;
            }
            if (i == minSearch) break;
        }
    }
    if (outNames.empty()) {
        size_t p = 0;
        while (size - p >= 30u && DetailLayeredAndHdrImg::RdU32LE(data + p) == 0x04034B50u) {
            uint16_t flags = DetailLayeredAndHdrImg::RdU16LE(data + p + 6);
            uint32_t cSize = DetailLayeredAndHdrImg::RdU32LE(data + p + 18);
            uint16_t fnLen = DetailLayeredAndHdrImg::RdU16LE(data + p + 26);
            uint16_t exLen = DetailLayeredAndHdrImg::RdU16LE(data + p + 28);
            if (fnLen > size - p - 30u) break;
            outNames.emplace_back(reinterpret_cast<const char*>(data + p + 30), fnLen);
            const uint64_t step64 = 30ULL + fnLen + exLen + cSize;
            if ((flags & 0x08u) != 0 || step64 > size - p) break;
            p += static_cast<size_t>(step64);
        }
    }
}

} // namespace DetailVectorAndRawImg
} // namespace Formats
