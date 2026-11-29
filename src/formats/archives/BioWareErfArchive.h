#pragma once
// BioWareErfArchive.h — BioWare Aurora Encapsulated Resource File reader & extractor (.erf, .mod, .hak, .nwm, .sav).
#include "../common/ArchiveFormatCommon.h"
#define E2_BIOWARE_TOP_LEVEL 1
#include "../common/BioWareCommon.h"
#undef E2_BIOWARE_TOP_LEVEL

namespace Explorer2::Formats {

inline bool InspectBioWareErfArchive(const uint8_t* data, size_t size, const std::wstring& extLower, ArchiveSummaryInfo& outInfo) {
    using namespace BioWareDetail;
    if (!data || size < 160u) return false;

    const bool magicErf = (std::memcmp(data, "ERF ", 4) == 0);
    const bool magicMod = (std::memcmp(data, "MOD ", 4) == 0);
    const bool magicHak = (std::memcmp(data, "HAK ", 4) == 0);
    const bool magicNwm = (std::memcmp(data, "NWM ", 4) == 0);
    const bool magicSav = (std::memcmp(data, "SAV ", 4) == 0);
    if (!(magicErf || magicMod || magicHak || magicNwm || magicSav)) return false;
    if (std::memcmp(data + 4u, "V1.0", 4) != 0 && std::memcmp(data + 4u, "V1.1", 4) != 0) return false;

    const bool isV11 = (std::memcmp(data + 4u, "V1.1", 4) == 0);
    const size_t keyStride = isV11 ? 40u : 24u; // V1.0 = 16B resRef, V1.1 = 32B resRef
    const size_t resRefMax = isV11 ? 32u : 16u;

    const uint32_t entryCount = BwU32(data + 16u);
    const uint32_t offKeyList = BwU32(data + 24u);
    const uint32_t offResList = BwU32(data + 28u);
    if (entryCount == 0u || entryCount > 250000u) return false;
    if (offKeyList < 160u || offResList < 160u) return false;
    if (offKeyList > size || static_cast<uint64_t>(entryCount) * keyStride > size - offKeyList) return false;
    if (offResList > size || static_cast<uint64_t>(entryCount) * 8ULL > size - offResList) return false;

    outInfo.entries.reserve(std::min<uint32_t>(entryCount, 8192u));
    std::unordered_map<std::wstring, uint32_t> seenNames;

    for (uint32_t i = 0; i < entryCount; ++i) {
        const uint8_t* kp = data + offKeyList + static_cast<size_t>(i) * keyStride;
        const uint8_t* rp = data + offResList + static_cast<size_t>(i) * 8u;
        const uint32_t dOff = BwU32(rp + 0u);
        const uint32_t dSz  = BwU32(rp + 4u);
        if (dSz > 0u && (dOff < 160u || dOff > size || dSz > size - dOff)) return false;

        std::wstring stem = ReadFixedResRef(kp, resRefMax);
        if (stem.empty()) {
            wchar_t fb[32] = {};
            swprintf_s(fb, L"res_%04u", i);
            stem = fb;
        }
        const uint16_t resType = BwU16(kp + (isV11 ? 36u : 20u));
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
    outInfo.formatName = (extLower == L".mod" || magicMod) ? L"BioWare Aurora Module (.mod)" :
                         (extLower == L".hak" || magicHak) ? L"BioWare Aurora HakPak (.hak)" :
                         (extLower == L".nwm" || magicNwm) ? L"Neverwinter Nights Campaign (.nwm)" :
                         (extLower == L".sav" || magicSav) ? L"BioWare Aurora Save Archive (.sav)" :
                                                             L"BioWare Aurora Encapsulated Resource (.erf)";
    DetailDiskAndGameArc::FinalizeArchiveTotals(outInfo);
    outInfo.valid = true;
    return true;
}

inline bool ExtractBioWareErfEntry(
    const uint8_t* data,
    size_t size,
    const std::wstring& extLower,
    const std::wstring& normTarget,
    std::vector<uint8_t>& outBytes)
{
    outBytes.clear();
    ArchiveSummaryInfo info;
    if (!InspectBioWareErfArchive(data, size, extLower, info)) return false;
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
