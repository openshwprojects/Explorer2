#pragma once
// WinAceArchive.h — WinACE 1.0 / 2.0 64-bit archive reader & stored-member extractor (.ace — "**ACE**").

#include "../common/ArchiveFormatCommon.h"

namespace Explorer2::Formats {

namespace DetailUnixAndLegacyArc {

inline bool ParseWinAceArchive(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    if (!data || size < 32u || std::memcmp(data + 7u, "**ACE**", 7) != 0) return false;

    const uint16_t mainHdrCrc = RdU16LE(data + 0u);
    const uint16_t mainHdrSz  = RdU16LE(data + 2u);
    if (mainHdrSz < 10u || mainHdrSz > size - 4u) return false;
    if (mainHdrCrc != 0u) {
        const uint16_t calcCrc16 = static_cast<uint16_t>(~::Explorer2::Checksum::Crc32(data + 4u, mainHdrSz));
        if (mainHdrCrc != calcCrc16) return false;
    }

    const uint8_t verExtr = data[14u];
    outInfo.formatName = (verExtr >= 20u) ? L"WinACE 2.0 Archive (.ace)" : L"WinACE Archive (.ace)";

    size_t pos = 0u;
    while (size - pos >= 7u && outInfo.entries.size() < 50000u) {
        const uint16_t hdrCrc  = RdU16LE(data + pos + 0u);
        const uint16_t hdrSz   = RdU16LE(data + pos + 2u);
        if (hdrSz < 3u || hdrSz > size - pos - 4u) break; // 32-bit overflow-safe

        if (hdrCrc != 0u) {
            const uint16_t calcCrc16 = static_cast<uint16_t>(~::Explorer2::Checksum::Crc32(data + pos + 4u, hdrSz));
            if (hdrCrc != calcCrc16) break;
        }

        const uint8_t  hdrType = data[pos + 4u];
        const uint16_t hdrFlgs = RdU16LE(data + pos + 5u);
        const bool isLarge64   = ((hdrFlgs & 0x4000u) != 0u);

        uint64_t addSz = 0ULL;
        if ((hdrFlgs & 0x0001u) != 0u) {
            if (isLarge64) {
                if (hdrSz < 11u) break;
                addSz = RdU64LE(data + pos + 7u);
            } else {
                if (hdrSz < 7u) break;
                addSz = RdU32LE(data + pos + 7u);
            }
        }

        const size_t dataStart = pos + 4u + static_cast<size_t>(hdrSz);
        if (addSz > size - dataStart) break; // Reject truncated / 32-bit overflowing payload size

        const size_t minFileHdr = isLarge64 ? 39u : 31u;
        if (hdrType == 1u && hdrSz >= minFileHdr) {
            const uint8_t* fh = data + pos + 4u;
            const uint64_t packSz  = isLarge64 ? RdU64LE(fh + 3u)  : RdU32LE(fh + 3u);
            const uint64_t origSz  = isLarge64 ? RdU64LE(fh + 11u) : RdU32LE(fh + 7u);
            const size_t   metaOff = isLarge64 ? 19u : 11u;
            const uint32_t dosTime = RdU32LE(fh + metaOff + 0u);
            const uint32_t attr    = RdU32LE(fh + metaOff + 4u);
            const uint32_t crc32   = RdU32LE(fh + metaOff + 8u);
            const uint8_t  compTp  = fh[metaOff + 12u];
            const uint16_t fnLen   = RdU16LE(fh + metaOff + 18u);

            if (minFileHdr + fnLen <= hdrSz && fnLen > 0u) {
                std::string fname(reinterpret_cast<const char*>(fh + minFileHdr), fnLen);
                std::wstring normP = ArchivePath::Normalize(PathUtils::Utf8ToWide(fname));
                if (!normP.empty()) {
                    ArchiveItemEntry item;
                    item.pathInArchive     = std::move(normP);
                    item.name              = ArchivePath::BaseName(item.pathInArchive);
                    item.isDirectory       = (attr & 0x10u) != 0u;
                    item.compressedSize    = packSz;
                    item.uncompressedSize  = origSz;
                    item.crc32             = crc32;
                    item.dosTime           = static_cast<uint16_t>(dosTime & 0xFFFFu);
                    item.dosDate           = static_cast<uint16_t>((dosTime >> 16) & 0xFFFFu);
                    item.rawDataOffset     = dataStart;
                    item.compressionMethod = ((hdrFlgs & 0x4000u) != 0u && compTp == 0u) ? 0u : compTp;
                    outInfo.entries.push_back(std::move(item));
                }
            }
        }

        pos = dataStart + static_cast<size_t>(addSz);
    }

    if (outInfo.entries.empty()) return false;
    DetailDiskAndGameArc::FinalizeArchiveTotals(outInfo);
    outInfo.valid = true;
    return true;
}

} // namespace DetailUnixAndLegacyArc

inline bool InspectWinAceArchive(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    return DetailUnixAndLegacyArc::ParseWinAceArchive(data, size, outInfo);
}

inline bool ExtractWinAceArchiveEntry(
    const uint8_t* data,
    size_t size,
    const std::wstring& normTarget,
    std::vector<uint8_t>& outBytes)
{
    outBytes.clear();
    ArchiveSummaryInfo info;
    if (!InspectWinAceArchive(data, size, info)) return false;
    for (const auto& e : info.entries) {
        if (!e.isDirectory && e.compressionMethod == 0u &&
            _wcsicmp(e.pathInArchive.c_str(), normTarget.c_str()) == 0 &&
            e.rawDataOffset <= size && e.uncompressedSize <= size - e.rawDataOffset)
        {
            const uint8_t* p = data + static_cast<size_t>(e.rawDataOffset);
            if (e.crc32 != 0u) {
                const uint32_t aceCrc = ~::Explorer2::Checksum::Crc32(p, static_cast<size_t>(e.uncompressedSize));
                const uint32_t stdCrc = ::Explorer2::Checksum::Crc32(p, static_cast<size_t>(e.uncompressedSize));
                if (e.crc32 != aceCrc && e.crc32 != stdCrc) return false;
            }
            outBytes.assign(p, p + static_cast<size_t>(e.uncompressedSize));
            return true;
        }
    }
    return false;
}

} // namespace Explorer2::Formats
