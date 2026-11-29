#pragma once
// BioWareRimArchive.h — BioWare Odyssey Resource Image reader & extractor (.rim).
#include "../common/ArchiveFormatCommon.h"
#define E2_BIOWARE_TOP_LEVEL 1
#include "../common/BioWareCommon.h"
#undef E2_BIOWARE_TOP_LEVEL

namespace Explorer2::Formats {

inline bool InspectBioWareRimArchive(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    using namespace BioWareDetail;
    if (!data || size < 120u) return false;
    if (std::memcmp(data, "RIM V1.0", 8) != 0) return false;

    const uint32_t entryCount = BwU32(data + 12u);
    uint32_t offList          = BwU32(data + 16u);
    if (offList == 0u) offList = 120u;
    if (entryCount == 0u || entryCount > 250000u || offList < 20u) return false;
    if (offList > size || static_cast<uint64_t>(entryCount) * 32ULL > size - offList) return false;

    outInfo.entries.reserve(std::min<uint32_t>(entryCount, 8192u));
    std::unordered_map<std::wstring, uint32_t> seenNames;

    for (uint32_t i = 0; i < entryCount; ++i) {
        const uint8_t* ep = data + offList + static_cast<size_t>(i) * 32u;
        const uint16_t resType = BwU16(ep + 16u);
        const uint32_t dOff    = BwU32(ep + 24u);
        const uint32_t dSz     = BwU32(ep + 28u);
        if (dSz > 0u && (dOff < 20u || dOff > size || dSz > size - dOff)) return false;

        std::wstring stem = ReadFixedResRef16(ep);
        if (stem.empty()) {
            wchar_t fb[32] = {};
            swprintf_s(fb, L"rim_%04u", i);
            stem = fb;
        }
        const std::wstring ext = ResTypeToExtension(resType);
        std::wstring fileName = stem + ext;
        std::wstring lowKey = PathUtils::ToLower(fileName);
        const uint32_t dupCount = seenNames[lowKey]++;
        if (dupCount > 0u) {
            fileName = stem + L"_" + std::to_wstring(dupCount) + ext;
        }

        ArchiveItemEntry e;
        e.pathInArchive     = fileName;
        e.name              = fileName;
        e.uncompressedSize  = dSz;
        e.compressedSize    = dSz;
        e.rawDataOffset     = dOff;
        e.compressionMethod = 0u;
        outInfo.entries.push_back(std::move(e));
    }

    if (outInfo.entries.empty()) return false;
    outInfo.formatName = L"BioWare Odyssey Resource Image (.rim)";
    DetailDiskAndGameArc::FinalizeArchiveTotals(outInfo);
    outInfo.valid = true;
    return true;
}

inline bool ExtractBioWareRimEntry(
    const uint8_t* data,
    size_t size,
    const std::wstring& normTarget,
    std::vector<uint8_t>& outBytes)
{
    outBytes.clear();
    ArchiveSummaryInfo info;
    if (!InspectBioWareRimArchive(data, size, info)) return false;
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
