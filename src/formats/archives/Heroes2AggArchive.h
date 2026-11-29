#pragma once
// Heroes2AggArchive.h — New World Computing Heroes of Might & Magic II Aggregate (.agg) Inspector & Extractor

namespace Explorer2::Formats {

inline bool InspectHeroes2AggArchive(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    if (!data || size < 29u) return false;

    const uint16_t count = ByteIO::RdU16LE(data);
    if (count == 0u || count > 16384u) return false;

    const uint64_t dirBytes  = static_cast<uint64_t>(count) * 12ULL;
    const uint64_t nameBytes = static_cast<uint64_t>(count) * 15ULL;
    if (2ULL + dirBytes + nameBytes > size) return false;

    const size_t dataFloor = static_cast<size_t>(2ULL + dirBytes);
    const size_t namesBase = size - static_cast<size_t>(nameBytes);

    outInfo.formatName = L"Heroes of Might and Magic II Archive (.agg)";
    outInfo.entries.reserve(std::min<uint16_t>(count, 4096u));

    for (uint16_t i = 0u; i < count; ++i) {
        const uint8_t* rec  = data + 2u + static_cast<size_t>(i) * 12u;
        const uint32_t crc  = ByteIO::RdU32LE(rec + 0u);
        const uint32_t fOff = ByteIO::RdU32LE(rec + 4u);
        const uint32_t fLen = ByteIO::RdU32LE(rec + 8u);
        (void)crc;

        if (fOff < dataFloor || fOff > namesBase || fLen > namesBase - fOff) {
            outInfo = {};
            return false;
        }

        const uint8_t* nmPtr = data + namesBase + static_cast<size_t>(i) * 15u;
        size_t nLen = 0u;
        while (nLen < 15u && nmPtr[nLen] != 0u) {
            if (nmPtr[nLen] < 0x21u || nmPtr[nLen] > 0x7Eu) {
                outInfo = {};
                return false;
            }
            ++nLen;
        }
        // Heroes II 8.3 names are NUL-terminated within 15 bytes (max 12 chars + NUL)
        if (nLen == 0u || nLen > 14u) {
            outInfo = {};
            return false;
        }

        std::string_view fnSv(reinterpret_cast<const char*>(nmPtr), nLen);
        if (!GamePakCommon::AppendRawFileEntry(outInfo, fnSv, fOff, fLen, size)) {
            outInfo = {};
            return false;
        }
    }

    if (outInfo.entries.empty()) return false;
    DetailDiskAndGameArc::FinalizeArchiveTotals(outInfo);
    outInfo.valid = true;
    return true;
}

inline bool ExtractHeroes2AggEntry(
    const uint8_t* data,
    size_t size,
    const std::wstring& normTarget,
    std::vector<uint8_t>& outBytes)
{
    return GamePakCommon::ExtractByParsedSummary(InspectHeroes2AggArchive, data, size, normTarget, outBytes);
}

} // namespace Explorer2::Formats
