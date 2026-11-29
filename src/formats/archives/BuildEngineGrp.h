#pragma once
// BuildEngineGrp.h — Build Engine GRP archive reader & extractor (.grp — "KenSilverman").

#include "../common/ArchiveFormatCommon.h"

namespace Explorer2::Formats {

namespace DetailUnixAndLegacyArc {

inline bool ParseBuildGrp(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    if (!data || size < 16u || std::memcmp(data, "KenSilverman", 12) != 0) return false;

    const uint32_t count = RdU32LE(data + 12u);
    if (count == 0u || count > 32768u || 16ULL + static_cast<uint64_t>(count) * 16ULL > size) return false;

    outInfo.formatName = L"Build Engine GRP Archive (.grp)";
    outInfo.entries.reserve(std::min<uint32_t>(count, 4096u));

    uint64_t dataOff = 16ULL + static_cast<uint64_t>(count) * 16ULL;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* ent = data + 16u + static_cast<size_t>(i) * 16u;
        const size_t fnLen = strnlen(reinterpret_cast<const char*>(ent), 12u);
        if (fnLen == 0u) return false;
        for (size_t k = 0; k < fnLen; ++k) {
            if (ent[k] < 0x20u || ent[k] > 0x7Eu) return false; // Printable 8.3 DOS name check
        }

        const uint32_t fSize = RdU32LE(ent + 12u);
        if (fSize > size - dataOff) return false; // Strict sequential lump bounds check

        std::string fname(reinterpret_cast<const char*>(ent), fnLen);
        std::wstring wp = ArchivePath::Normalize(PathUtils::Utf8ToWide(fname));
        if (wp.empty()) return false;

        ArchiveItemEntry item;
        item.pathInArchive     = std::move(wp);
        item.name              = ArchivePath::BaseName(item.pathInArchive);
        item.uncompressedSize  = fSize;
        item.compressedSize    = fSize;
        item.rawDataOffset     = dataOff;
        item.compressionMethod = 0u;
        outInfo.entries.push_back(std::move(item));
        dataOff += fSize;
    }

    if (outInfo.entries.empty()) return false;
    DetailDiskAndGameArc::FinalizeArchiveTotals(outInfo);
    outInfo.valid = true;
    return true;
}

} // namespace DetailUnixAndLegacyArc

inline bool InspectBuildEngineGrp(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    return DetailUnixAndLegacyArc::ParseBuildGrp(data, size, outInfo);
}

inline bool ExtractBuildEngineGrpEntry(
    const uint8_t* data,
    size_t size,
    const std::wstring& normTarget,
    std::vector<uint8_t>& outBytes)
{
    outBytes.clear();
    ArchiveSummaryInfo info;
    if (!InspectBuildEngineGrp(data, size, info)) return false;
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
