#pragma once
// PlayStationPsarcArchive.h — Sony PlayStation PSARC v1.4 (.psarc — "PSAR") Inspector & Extractor

namespace Explorer2::Formats {

namespace DetailPsarc {

inline uint64_t RdU40BE(const uint8_t* p) noexcept {
    return (static_cast<uint64_t>(p[0]) << 32) |
           (static_cast<uint64_t>(p[1]) << 24) |
           (static_cast<uint64_t>(p[2]) << 16) |
           (static_cast<uint64_t>(p[3]) <<  8) |
           static_cast<uint64_t>(p[4]);
}

inline bool ExtractPsarcEntryByIndex(
    const uint8_t* data,
    size_t size,
    uint32_t tocLength,
    uint32_t numFiles,
    uint32_t blockSize,
    std::string_view compTag,
    uint32_t entryIdx,
    std::vector<uint8_t>& outBytes)
{
    outBytes.clear();
    if (entryIdx >= numFiles) return false;
    const size_t entriesStart = 32u;
    const size_t blocksStart  = entriesStart + static_cast<size_t>(numFiles) * 30u;
    if (blocksStart > tocLength || tocLength > size) return false;

    const size_t zWidth = (blockSize <= 65536u) ? 2u : (blockSize <= 16777216u ? 3u : 4u);
    const size_t totalBlocks = (tocLength - blocksStart) / zWidth;

    const uint8_t* ent    = data + entriesStart + static_cast<size_t>(entryIdx) * 30u;
    uint32_t zIdx         = ByteIO::RdU32BE(ent + 16u);
    const uint64_t uncomp = RdU40BE(ent + 20u);
    uint64_t curOff       = RdU40BE(ent + 25u);

    if (uncomp == 0ULL) return true;
    if (uncomp > 128ULL * 1024ULL * 1024ULL || curOff > size) return false;
    outBytes.reserve(static_cast<size_t>(uncomp));

    while (outBytes.size() < uncomp) {
        if (zIdx >= totalBlocks) return false;
        const uint8_t* zp = data + blocksStart + static_cast<size_t>(zIdx) * zWidth;
        ++zIdx;
        uint32_t cBlockSz = 0u;
        if (zWidth == 2u)      cBlockSz = ByteIO::RdU16BE(zp);
        else if (zWidth == 3u) cBlockSz = (static_cast<uint32_t>(zp[0]) << 16) | (static_cast<uint32_t>(zp[1]) << 8) | zp[2];
        else                   cBlockSz = ByteIO::RdU32BE(zp);

        const size_t remUncomp = static_cast<size_t>(uncomp) - outBytes.size();
        const size_t expectChunk = std::min<size_t>(remUncomp, blockSize);
        // In PSARC, zSize == 0 encodes a full `blockSize` uncompressed block!
        const size_t physSz = (cBlockSz == 0u) ? blockSize : cBlockSz;
        if (curOff > size || physSz > size - curOff) return false;

        const uint8_t* chunkPtr = data + static_cast<size_t>(curOff);
        curOff += physSz;

        if (compTag == "none" || physSz == expectChunk) {
            outBytes.insert(outBytes.end(), chunkPtr, chunkPtr + std::min(physSz, remUncomp));
        } else if (compTag == "zlib" && physSz >= 2u && chunkPtr[0] == 0x78u) {
            std::vector<uint8_t> dec;
            if (!ZipDeflate::InflateZlib(chunkPtr, physSz, dec, blockSize + 1024u)) return false;
            outBytes.insert(outBytes.end(), dec.begin(), dec.end());
        } else {
            return false;
        }
    }

    if (outBytes.size() > uncomp) outBytes.resize(static_cast<size_t>(uncomp));
    return outBytes.size() == uncomp;
}

inline bool ParseOrExtractPsarc(
    const uint8_t* data,
    size_t size,
    ArchiveSummaryInfo* outInfo,
    const std::wstring* normTarget,
    std::vector<uint8_t>* outBytes)
{
    if (!data || size < 62u || std::memcmp(data, "PSAR", 4) != 0) return false;
    const uint16_t verMaj = ByteIO::RdU16BE(data + 4u);
    const uint16_t verMin = ByteIO::RdU16BE(data + 6u);
    if (verMaj != 1u || verMin > 10u) return false;

    std::string_view compTag(reinterpret_cast<const char*>(data + 8u), 4u);
    if (compTag != "zlib" && compTag != "none" && compTag != "lzma") return false;

    const uint32_t tocLength    = ByteIO::RdU32BE(data + 12u);
    const uint32_t tocEntrySize = ByteIO::RdU32BE(data + 16u);
    const uint32_t numFiles     = ByteIO::RdU32BE(data + 20u);
    const uint32_t blockSize    = ByteIO::RdU32BE(data + 24u);
    const uint32_t arcFlags     = ByteIO::RdU32BE(data + 28u);

    if ((arcFlags & 4u) != 0u) return false; // TOC encrypted
    if (tocEntrySize != 30u || numFiles < 2u || numFiles > 250000u) return false;
    if (blockSize < 512u || blockSize > 16u * 1024u * 1024u) return false;
    if (tocLength < 32ULL + static_cast<uint64_t>(numFiles) * 30ULL || tocLength > size) return false;

    // Entry 0 is the newline-delimited manifest for entries 1 .. numFiles - 1
    std::vector<uint8_t> manifestBytes;
    if (!ExtractPsarcEntryByIndex(data, size, tocLength, numFiles, blockSize, compTag, 0u, manifestBytes)) {
        return false;
    }

    std::string_view manifestSv(reinterpret_cast<const char*>(manifestBytes.data()), manifestBytes.size());
    std::vector<std::string> names;
    names.reserve(numFiles - 1u);
    size_t mp = 0u;
    std::string_view ln;
    while (ReaderText::NextLineSv(manifestSv, mp, ln) && names.size() < numFiles - 1u) {
        ln = ReaderText::TrimSv(ln);
        if (!ln.empty()) names.emplace_back(ln);
    }

    if (outInfo) {
        outInfo->formatName = L"PlayStation PSARC Archive (.psarc)";
    }

    for (uint32_t i = 1u; i < numFiles; ++i) {
        const uint8_t* ent = data + 32u + static_cast<size_t>(i) * 30u;
        const uint64_t uncomp = RdU40BE(ent + 20u);
        const uint64_t fOff   = RdU40BE(ent + 25u);
        if (fOff > size) return false;

        std::string rawName = (i - 1u < names.size()) ? names[i - 1u] : ("entry_" + std::to_string(i) + ".bin");
        std::string cleanRel;
        if (!GamePakCommon::SanitizeRelativeArchivePath(rawName, cleanRel)) {
            cleanRel = "entry_" + std::to_string(i) + ".bin";
        }
        std::wstring wPath = ArchivePath::Normalize(PathUtils::Utf8ToWide(cleanRel));

        if (normTarget && outBytes) {
            if (DetailDiskAndGameArc::PathEqualsCI(wPath, *normTarget)) {
                return ExtractPsarcEntryByIndex(data, size, tocLength, numFiles, blockSize, compTag, i, *outBytes);
            }
        } else if (outInfo) {
            ArchiveItemEntry item{};
            item.pathInArchive     = std::move(wPath);
            item.name              = ArchivePath::BaseName(item.pathInArchive);
            item.uncompressedSize  = uncomp;
            item.compressedSize    = uncomp;
            item.rawDataOffset     = fOff;
            item.compressionMethod = (compTag == "none") ? 0u : 8u;
            outInfo->entries.push_back(std::move(item));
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

} // namespace DetailPsarc

inline bool InspectPlayStationPsarcArchive(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    return DetailPsarc::ParseOrExtractPsarc(data, size, &outInfo, nullptr, nullptr);
}

inline bool ExtractPlayStationPsarcEntry(
    const uint8_t* data,
    size_t size,
    const std::wstring& normTarget,
    std::vector<uint8_t>& outBytes)
{
    outBytes.clear();
    return DetailPsarc::ParseOrExtractPsarc(data, size, nullptr, &normTarget, &outBytes);
}

} // namespace Explorer2::Formats
