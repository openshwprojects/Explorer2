#pragma once
// MozillaMarArchive.h — Mozilla Application Update Archive (.mar — "MAR1") Inspector & Extractor

namespace Explorer2::Formats {

namespace DetailPkgMiddlewareArc {

inline bool ParseMozillaMar(
    const uint8_t* data,
    size_t size,
    ArchiveSummaryInfo* outInfo,
    const std::wstring* normTarget,
    std::vector<uint8_t>* outBytes)
{
    if (!data || size < 16u || std::memcmp(data, "MAR1", 4) != 0) return false;

    const uint32_t indexOff = ByteIO::RdU32BE(data + 4u);
    if (indexOff < 8u || indexOff > size - 4u) return false;

    const uint32_t indexSize = ByteIO::RdU32BE(data + indexOff);
    if (indexSize == 0u || indexSize > size - indexOff - 4u) return false;

    size_t pos = static_cast<size_t>(indexOff) + 4u;
    const size_t indexEnd = pos + static_cast<size_t>(indexSize);

    if (outInfo) {
        outInfo->formatName = L"Mozilla Update Archive (.mar)";
    }

    size_t entryCount = 0u;
    while (pos < indexEnd && entryCount < 65536u) {
        if (indexEnd - pos < 13u) return false; // 12B fields + at least 1 char + NUL
        const uint32_t fOff   = ByteIO::RdU32BE(data + pos + 0u);
        const uint32_t fLen   = ByteIO::RdU32BE(data + pos + 4u);
        const uint32_t fFlags = ByteIO::RdU32BE(data + pos + 8u);
        (void)fFlags;
        pos += 12u;

        size_t nulPos = pos;
        while (nulPos < indexEnd && data[nulPos] != 0u) ++nulPos;
        if (nulPos >= indexEnd || nulPos == pos) return false;

        std::string_view rawName(reinterpret_cast<const char*>(data + pos), nulPos - pos);
        pos = nulPos + 1u;

        if (fOff < 8u || fOff > size || fLen > size - fOff) return false;

        std::string cleanRel;
        if (!GamePakCommon::SanitizeRelativeArchivePath(rawName, cleanRel)) return false;
        std::wstring wPath = ArchivePath::Normalize(PathUtils::Utf8ToWide(cleanRel));
        if (wPath.empty()) return false;

        const uint8_t* pay = data + fOff;
        const bool isXz  = (fLen >= 12u && std::memcmp(pay, "\xFD" "7zXZ\x00", 6) == 0);
        const bool isBz2 = (!isXz && fLen >= 10u && pay[0] == 'B' && pay[1] == 'Z' && pay[2] == 'h' &&
                            pay[3] >= '1' && pay[3] <= '9');

        if (normTarget && outBytes) {
            if (DetailDiskAndGameArc::PathEqualsCI(wPath, *normTarget)) {
                if (isXz)  return StreamCodecs::DecompressXzStream(pay, fLen, *outBytes);
                if (isBz2) return StreamCodecs::DecompressBzip2Stream(pay, fLen, *outBytes);
                outBytes->assign(pay, pay + fLen);
                return true;
            }
        } else if (outInfo) {
            ArchiveItemEntry item{};
            item.pathInArchive     = std::move(wPath);
            item.name              = ArchivePath::BaseName(item.pathInArchive);
            item.compressedSize    = fLen;
            item.uncompressedSize  = fLen;
            item.rawDataOffset     = fOff;
            item.compressionMethod = isXz ? 95u : (isBz2 ? 12u : 0u);
            if ((isXz || isBz2) && fLen <= 4u * 1024u * 1024u) {
                std::vector<uint8_t> probe;
                const bool okDec = isXz ? StreamCodecs::DecompressXzStream(pay, fLen, probe, 32u * 1024u * 1024u)
                                        : StreamCodecs::DecompressBzip2Stream(pay, fLen, probe, 32u * 1024u * 1024u);
                if (okDec) item.uncompressedSize = probe.size();
            }
            outInfo->entries.push_back(std::move(item));
        }
        ++entryCount;
    }

    if (outInfo) {
        if (outInfo->entries.empty()) return false;
        DetailDiskAndGameArc::FinalizeArchiveTotals(*outInfo);
        outInfo->valid = true;
        return true;
    }
    return false;
}

} // namespace DetailPkgMiddlewareArc

inline bool InspectMozillaMarArchive(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    return DetailPkgMiddlewareArc::ParseMozillaMar(data, size, &outInfo, nullptr, nullptr);
}

inline bool ExtractMozillaMarEntry(
    const uint8_t* data,
    size_t size,
    const std::wstring& normTarget,
    std::vector<uint8_t>& outBytes)
{
    outBytes.clear();
    return DetailPkgMiddlewareArc::ParseMozillaMar(data, size, nullptr, &normTarget, &outBytes);
}

} // namespace Explorer2::Formats
