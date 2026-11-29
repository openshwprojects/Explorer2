#pragma once
// QuakePak.h — Quake Engine PACK archive reader & extractor (.pak — "PACK").
// ("SPAK" .sin archives are handled exclusively by RitualSinSpakArchive.h.)

#include "../common/ArchiveFormatCommon.h"

namespace Explorer2::Formats {

namespace DetailDiskAndGameArc {

inline bool ParseQuakePak(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    if (!data || size < 12u || std::memcmp(data, "PACK", 4) != 0) return false;

    const uint32_t dirOff = RdU32LE(data + 4u);
    const uint32_t dirLen = RdU32LE(data + 8u);
    if (dirOff < 12u || dirOff > size || dirLen == 0u || dirLen > size - dirOff || (dirLen % 64u) != 0u) {
        return false;
    }

    const uint32_t count = dirLen / 64u;
    if (count > 65536u) return false;

    outInfo.formatName = L"Quake PAK";
    outInfo.entries.reserve(std::min<uint32_t>(count, 4096u));

    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* rec = data + dirOff + static_cast<size_t>(i) * 64u;
        const size_t fnLen = strnlen(reinterpret_cast<const char*>(rec), 56u);
        if (fnLen == 0u) return false;
        for (size_t k = 0; k < fnLen; ++k) {
            const uint8_t c = rec[k];
            if (c < 0x20u || c == 0x7Fu) return false; // Reject non-printable binary directory garbage
        }

        const uint32_t fOff = RdU32LE(rec + 56u);
        const uint32_t fLen = RdU32LE(rec + 60u);
        if (fOff > size || fLen > size - fOff) return false; // Strict lump bounds validation

        std::string rawName(reinterpret_cast<const char*>(rec), fnLen);
        std::wstring wp = ArchivePath::Normalize(PathUtils::Utf8ToWide(rawName));
        if (wp.empty()) continue;

        ArchiveItemEntry item;
        item.pathInArchive     = std::move(wp);
        item.name              = ArchivePath::BaseName(item.pathInArchive);
        item.uncompressedSize  = fLen;
        item.compressedSize    = fLen;
        item.rawDataOffset     = fOff;
        item.compressionMethod = 0u;
        outInfo.entries.push_back(std::move(item));
    }

    if (outInfo.entries.empty()) return false;
    FinalizeArchiveTotals(outInfo);
    outInfo.valid = true;
    return true;
}

} // namespace DetailDiskAndGameArc

inline bool InspectQuakePak(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    return DetailDiskAndGameArc::ParseQuakePak(data, size, outInfo);
}

inline bool ExtractQuakePakEntry(
    const uint8_t* data,
    size_t size,
    const std::wstring& normTarget,
    std::vector<uint8_t>& outBytes)
{
    outBytes.clear();
    ArchiveSummaryInfo info;
    if (!InspectQuakePak(data, size, info)) return false;
    for (const auto& e : info.entries) {
        if (!e.isDirectory && _wcsicmp(e.pathInArchive.c_str(), normTarget.c_str()) == 0 &&
            e.rawDataOffset <= size && e.uncompressedSize <= size - e.rawDataOffset)
        {
            const uint8_t* p = data + static_cast<size_t>(e.rawDataOffset);
            outBytes.assign(p, p + static_cast<size_t>(e.uncompressedSize));
            return true;
        }
    }
    return false;
}

} // namespace Explorer2::Formats
