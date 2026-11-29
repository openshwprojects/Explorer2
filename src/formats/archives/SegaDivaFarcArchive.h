#pragma once
// SegaDivaFarcArchive.h — Sega Project DIVA File Archive (.farc — "FArc" & "FArC") Inspector & Extractor

namespace Explorer2::Formats {

namespace DetailSegaFarc {

inline bool ParseOrExtractFarc(
    const uint8_t* data,
    size_t size,
    ArchiveSummaryInfo* outInfo,
    const std::wstring* normTarget,
    std::vector<uint8_t>* outBytes)
{
    if (!data || size < 16u) return false;
    const bool isUncomp = (std::memcmp(data, "FArc", 4) == 0);
    const bool isGzip   = (std::memcmp(data, "FArC", 4) == 0);
    if (!isUncomp && !isGzip) return false;

    const uint32_t hdrBodyLen = ByteIO::RdU32BE(data + 4u);
    if (hdrBodyLen < 8u || hdrBodyLen > size - 8u) return false;
    const size_t hdrEnd = 8u + static_cast<size_t>(hdrBodyLen);

    // Alignment field sits at +8..+11
    size_t pos = 12u;
    const size_t numFieldsAfterName = isGzip ? 12u : 8u;

    if (outInfo) {
        outInfo->formatName = isGzip ? L"Sega DIVA Compressed Archive (.farc FArC)"
                                     : L"Sega DIVA Archive (.farc FArc)";
    }

    size_t count = 0u;
    while (pos < hdrEnd && count < 65536u) {
        size_t nulPos = pos;
        while (nulPos < hdrEnd && data[nulPos] != 0u) {
            if (data[nulPos] < 0x20u || data[nulPos] > 0x7Eu) return false;
            ++nulPos;
        }
        if (nulPos >= hdrEnd || nulPos == pos) return false;
        std::string_view rawName(reinterpret_cast<const char*>(data + pos), nulPos - pos);
        pos = nulPos + 1u;

        if (hdrEnd - pos < numFieldsAfterName) return false;
        const uint32_t fOff     = ByteIO::RdU32BE(data + pos + 0u);
        const uint32_t compSz   = ByteIO::RdU32BE(data + pos + 4u);
        const uint32_t uncompSz = isGzip ? ByteIO::RdU32BE(data + pos + 8u) : compSz;
        pos += numFieldsAfterName;

        if (fOff < hdrEnd || fOff > size || compSz > size - fOff) return false;

        std::string cleanRel;
        if (!GamePakCommon::SanitizeRelativeArchivePath(rawName, cleanRel)) return false;
        std::wstring wPath = ArchivePath::Normalize(PathUtils::Utf8ToWide(cleanRel));

        const uint8_t* pay = data + fOff;
        const bool entryIsGz = isGzip && compSz >= 18u && pay[0] == 0x1Fu && pay[1] == 0x8Bu;

        if (normTarget && outBytes) {
            if (DetailDiskAndGameArc::PathEqualsCI(wPath, *normTarget)) {
                if (entryIsGz) {
                    return ZipDeflate::InflateGzip(pay, compSz, *outBytes);
                }
                outBytes->assign(pay, pay + compSz);
                return true;
            }
        } else if (outInfo) {
            ArchiveItemEntry e{};
            e.pathInArchive     = std::move(wPath);
            e.name              = ArchivePath::BaseName(e.pathInArchive);
            e.compressedSize    = compSz;
            e.uncompressedSize  = uncompSz;
            e.rawDataOffset     = fOff;
            e.compressionMethod = entryIsGz ? 8u : 0u;
            outInfo->entries.push_back(std::move(e));
        }
        ++count;
    }

    if (outInfo) {
        if (outInfo->entries.empty()) return false;
        DetailDiskAndGameArc::FinalizeArchiveTotals(*outInfo);
        outInfo->valid = true;
        return true;
    }
    return false;
}

} // namespace DetailSegaFarc

inline bool InspectSegaDivaFarcArchive(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    return DetailSegaFarc::ParseOrExtractFarc(data, size, &outInfo, nullptr, nullptr);
}

inline bool ExtractSegaDivaFarcEntry(
    const uint8_t* data,
    size_t size,
    const std::wstring& normTarget,
    std::vector<uint8_t>& outBytes)
{
    outBytes.clear();
    return DetailSegaFarc::ParseOrExtractFarc(data, size, nullptr, &normTarget, &outBytes);
}

} // namespace Explorer2::Formats
