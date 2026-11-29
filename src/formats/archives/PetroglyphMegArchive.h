#pragma once
// PetroglyphMegArchive.h — Petroglyph Alamo Engine Mega File (.meg v1/v2/v3) Inspector & Extractor

namespace Explorer2::Formats {

inline bool InspectPetroglyphMegArchive(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    if (!data || size < 28u) return false;

    const uint32_t d0 = ByteIO::RdU32LE(data + 0u);
    const uint32_t d1 = ByteIO::RdU32LE(data + 4u);

    uint32_t numNames = 0u;
    uint32_t numFiles = 0u;
    uint32_t dataStartFloor = 8u;
    size_t pos = 8u;
    int megVer = 1;

    if ((d0 == 0xFFFFFFFFu || d0 == 0x8FFFFFFFu) && d1 == 0x3F7D70A4u) {
        if (d0 == 0x8FFFFFFFu) return false; // encrypted v3 .meg cannot be listed without game key
        if (size < 24u) return false;
        megVer = 2;
        dataStartFloor = ByteIO::RdU32LE(data + 8u);
        numFiles       = ByteIO::RdU32LE(data + 12u);
        numNames       = ByteIO::RdU32LE(data + 16u);
        pos = 20u;
        // Mega v3 has an extra 4-byte filenamesSize field at +20 when dataStartFloor >= 24 + ...
        if (size >= 28u) {
            const uint32_t maybeFnTblSz = ByteIO::RdU32LE(data + 20u);
            const uint16_t lenAt20 = ByteIO::RdU16LE(data + 20u);
            if (lenAt20 == 0u || (24ULL + maybeFnTblSz + static_cast<uint64_t>(numFiles) * 20ULL == dataStartFloor)) {
                megVer = 3;
                pos = 24u;
            }
        }
    } else {
        // Mega v1: [numNames:u32le][numFiles:u32le], where numNames == numFiles
        numNames = d0;
        numFiles = d1;
        if (numNames == 0u || numNames != numFiles || numFiles > 131072u) return false;
    }

    if (numNames == 0u || numFiles == 0u || numNames > 131072u || numFiles > 131072u) return false;

    std::vector<std::string> names;
    names.reserve(std::min<uint32_t>(numNames, 4096u));
    for (uint32_t i = 0u; i < numNames; ++i) {
        if (size - pos < 2u) return false;
        const uint16_t sLen = ByteIO::RdU16LE(data + pos);
        pos += 2u;
        if (sLen == 0u || sLen > 512u || sLen > size - pos) return false;
        for (uint16_t k = 0u; k < sLen; ++k) {
            const uint8_t c = data[pos + k];
            if (c < 0x20u || c > 0x7Eu) return false;
        }
        names.emplace_back(reinterpret_cast<const char*>(data + pos), sLen);
        pos += sLen;
    }

    const size_t recStride = 20u; // [crc:4][idx:4][size:4][start:4][nameIdx:4] (or v3 [flags:2][crc:4][idx:4][size:4][start:4][nameIdx:2])
    if (static_cast<uint64_t>(numFiles) * recStride > size - pos) return false;
    const size_t minDataOff = std::max<size_t>(dataStartFloor, pos + static_cast<size_t>(numFiles) * recStride);

    outInfo.formatName = L"Petroglyph Mega Archive (.meg v" + std::to_wstring(megVer) + L")";
    outInfo.entries.reserve(std::min<uint32_t>(numFiles, 4096u));

    for (uint32_t i = 0u; i < numFiles; ++i) {
        const uint8_t* rp = data + pos + static_cast<size_t>(i) * recStride;
        uint32_t crc = 0u, fSize = 0u, fStart = 0u, nameIdx = 0u;
        if (megVer == 3 && ByteIO::RdU16LE(rp) == 0u && ByteIO::RdU16LE(rp + 18u) < numNames) {
            crc     = ByteIO::RdU32LE(rp + 2u);
            fSize   = ByteIO::RdU32LE(rp + 10u);
            fStart  = ByteIO::RdU32LE(rp + 14u);
            nameIdx = ByteIO::RdU16LE(rp + 18u);
        } else {
            crc     = ByteIO::RdU32LE(rp + 0u);
            fSize   = ByteIO::RdU32LE(rp + 8u);
            fStart  = ByteIO::RdU32LE(rp + 12u);
            nameIdx = ByteIO::RdU32LE(rp + 16u);
        }

        if (nameIdx >= names.size() || fStart < minDataOff || fStart > size || fSize > size - fStart) {
            outInfo = {};
            return false;
        }
        if (!GamePakCommon::AppendRawFileEntry(outInfo, names[nameIdx], fStart, fSize, size)) {
            outInfo = {};
            return false;
        }
        outInfo.entries.back().crc32 = crc;
    }

    if (outInfo.entries.empty()) return false;
    DetailDiskAndGameArc::FinalizeArchiveTotals(outInfo);
    outInfo.valid = true;
    return true;
}

inline bool ExtractPetroglyphMegEntry(
    const uint8_t* data,
    size_t size,
    const std::wstring& normTarget,
    std::vector<uint8_t>& outBytes)
{
    return GamePakCommon::ExtractByParsedSummary(InspectPetroglyphMegArchive, data, size, normTarget, outBytes);
}

} // namespace Explorer2::Formats
