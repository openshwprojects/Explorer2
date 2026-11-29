#pragma once
// RelicEssenceSgaArchive.h — Relic Entertainment Essence / Dawn of War SGA (.sga — "_ARCHIVE") Inspector & Extractor

namespace Explorer2::Formats {

namespace DetailRelicSga {

inline std::string ReadTocCString(const uint8_t* toc, size_t tocSize, uint32_t relOff) {
    if (relOff >= tocSize) return {};
    size_t e = relOff;
    while (e < tocSize && toc[e] != 0u && e - relOff < 512u) ++e;
    return std::string(reinterpret_cast<const char*>(toc + relOff), e - relOff);
}

inline bool ParseOrExtractSga(
    const uint8_t* data,
    size_t size,
    ArchiveSummaryInfo* outInfo,
    const std::wstring* normTarget,
    std::vector<uint8_t>* outBytes)
{
    // 180-byte SGA v2/v4 header + 24-byte TOC header = 204 bytes minimum
    if (!data || size < 204u || std::memcmp(data, "_ARCHIVE", 8) != 0) return false;

    const uint32_t ver = ByteIO::RdU32LE(data + 8u);
    if (ver != 2u && ver != 4u) return false;

    const uint32_t tocSize    = ByteIO::RdU32LE(data + 172u);
    const uint32_t dataOffset = ByteIO::RdU32LE(data + 176u);
    const size_t tocBase      = 180u;

    if (tocSize < 24u || tocSize > size - tocBase || dataOffset > size) return false;
    const uint8_t* toc = data + tocBase;

    const uint32_t folderOff = ByteIO::RdU32LE(toc + 6u);
    const uint16_t folderCnt = ByteIO::RdU16LE(toc + 10u);
    const uint32_t fileOff   = ByteIO::RdU32LE(toc + 12u);
    const uint16_t fileCnt   = ByteIO::RdU16LE(toc + 16u);
    const uint32_t strOff    = ByteIO::RdU32LE(toc + 18u);

    if (fileCnt == 0u || strOff > tocSize) return false;
    const size_t folderStride = 12u;
    const size_t fileStride   = (ver == 2u) ? 20u : 22u;
    if (folderOff > tocSize || static_cast<size_t>(folderCnt) * folderStride > tocSize - folderOff) return false;
    if (fileOff > tocSize   || static_cast<size_t>(fileCnt)   * fileStride   > tocSize - fileOff)   return false;

    if (outInfo) {
        outInfo->formatName = L"Relic SGA Archive (.sga v" + std::to_wstring(ver) + L")";
    }

    // Build folder prefix table (SGA folder names in TOC are already full relative paths or leaf names)
    std::vector<std::string> folderPaths(folderCnt);
    for (uint16_t fi = 0u; fi < folderCnt; ++fi) {
        const uint8_t* fp = toc + folderOff + static_cast<size_t>(fi) * folderStride;
        const uint32_t nmRel = ByteIO::RdU32LE(fp + 0u);
        folderPaths[fi] = ReadTocCString(toc, tocSize, strOff + nmRel);
    }

    // Map each file index to its owning folder via [fileStart, fileStop)
    std::vector<int> fileOwnerFolder(fileCnt, -1);
    for (uint16_t fi = 0u; fi < folderCnt; ++fi) {
        const uint8_t* fp = toc + folderOff + static_cast<size_t>(fi) * folderStride;
        const uint16_t fStart = ByteIO::RdU16LE(fp + 8u);
        const uint16_t fStop  = ByteIO::RdU16LE(fp + 10u);
        for (uint16_t k = fStart; k < fStop && k < fileCnt; ++k) {
            fileOwnerFolder[k] = static_cast<int>(fi);
        }
    }

    for (uint16_t i = 0u; i < fileCnt; ++i) {
        const uint8_t* ep = toc + fileOff + static_cast<size_t>(i) * fileStride;
        uint32_t nmRel = 0u, relDataOff = 0u, compSz = 0u, uncompSz = 0u, unixTs = 0u;
        uint16_t flags = 0u;
        if (ver == 2u) {
            nmRel      = ByteIO::RdU32LE(ep + 0u);
            flags      = static_cast<uint16_t>(ByteIO::RdU32LE(ep + 4u) & 0xFFFFu);
            relDataOff = ByteIO::RdU32LE(ep + 8u);
            compSz     = ByteIO::RdU32LE(ep + 12u);
            uncompSz   = ByteIO::RdU32LE(ep + 16u);
        } else {
            nmRel      = ByteIO::RdU32LE(ep + 0u);
            relDataOff = ByteIO::RdU32LE(ep + 4u);
            compSz     = ByteIO::RdU32LE(ep + 8u);
            uncompSz   = ByteIO::RdU32LE(ep + 12u);
            unixTs     = ByteIO::RdU32LE(ep + 16u);
            flags      = ByteIO::RdU16LE(ep + 20u);
        }

        std::string leaf = ReadTocCString(toc, tocSize, strOff + nmRel);
        if (leaf.empty()) return false;
        std::string fullRel = leaf;
        if (fileOwnerFolder[i] >= 0 && !folderPaths[static_cast<size_t>(fileOwnerFolder[i])].empty()) {
            fullRel = folderPaths[static_cast<size_t>(fileOwnerFolder[i])] + "/" + leaf;
        }
        std::string cleanRel;
        if (!GamePakCommon::SanitizeRelativeArchivePath(fullRel, cleanRel)) return false;

        const uint64_t absOff = static_cast<uint64_t>(dataOffset) + relDataOff;
        if (absOff > size || compSz > size - absOff) return false;
        const bool isZlib = (flags != 0u || compSz != uncompSz);

        std::wstring wPath = ArchivePath::Normalize(PathUtils::Utf8ToWide(cleanRel));
        if (normTarget && outBytes) {
            if (DetailDiskAndGameArc::PathEqualsCI(wPath, *normTarget)) {
                const uint8_t* pay = data + static_cast<size_t>(absOff);
                if (!isZlib) {
                    outBytes->assign(pay, pay + compSz);
                    return true;
                }
                return ZipDeflate::InflateZlib(pay, compSz, *outBytes);
            }
        } else if (outInfo) {
            ArchiveItemEntry e{};
            e.pathInArchive     = std::move(wPath);
            e.name              = ArchivePath::BaseName(e.pathInArchive);
            e.compressedSize    = compSz;
            e.uncompressedSize  = uncompSz;
            e.rawDataOffset     = absOff;
            e.compressionMethod = isZlib ? 8u : 0u;
            GamePakCommon::UnixSecToDosDateTime(unixTs, e.dosDate, e.dosTime);
            outInfo->entries.push_back(std::move(e));
        }
    }

    if (outInfo) {
        if (outInfo->entries.empty()) return false;
        DetailDiskAndGameArc::FinalizeArchiveTotals(*outInfo);
        outInfo->valid = true;
        return true;
    }
    return false;
}

} // namespace DetailRelicSga

inline bool InspectRelicEssenceSgaArchive(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    return DetailRelicSga::ParseOrExtractSga(data, size, &outInfo, nullptr, nullptr);
}

inline bool ExtractRelicEssenceSgaEntry(
    const uint8_t* data,
    size_t size,
    const std::wstring& normTarget,
    std::vector<uint8_t>& outBytes)
{
    outBytes.clear();
    return DetailRelicSga::ParseOrExtractSga(data, size, nullptr, &normTarget, &outBytes);
}

} // namespace Explorer2::Formats
