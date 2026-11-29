#pragma once
// TotalAnnihilationHpi.h — Cavedog Total Annihilation HPI (.hpi — "HAPI") Inspector & Extractor

namespace Explorer2::Formats {

namespace DetailTaHpi {

struct HpiReader {
    const uint8_t* data = nullptr;
    size_t size = 0u;
    uint32_t tKey = 0u;

    uint8_t ByteAt(size_t off) const noexcept {
        const uint8_t b = data[off];
        if (tKey == 0u) return b;
        return static_cast<uint8_t>((static_cast<uint32_t>(off) ^ tKey) ^ static_cast<uint32_t>(~b));
    }

    bool ReadSlice(size_t off, void* dst, size_t len) const noexcept {
        if (off > size || len > size - off) return false;
        uint8_t* out = static_cast<uint8_t*>(dst);
        if (tKey == 0u) {
            std::memcpy(out, data + off, len);
        } else {
            for (size_t i = 0; i < len; ++i) out[i] = ByteAt(off + i);
        }
        return true;
    }

    bool ReadU32(size_t off, uint32_t& outV) const noexcept {
        uint8_t b[4]{};
        if (!ReadSlice(off, b, 4u)) return false;
        outV = ByteIO::RdU32LE(b);
        return true;
    }

    bool ReadCString(size_t off, std::string& outS) const {
        outS.clear();
        if (off >= size) return false;
        for (size_t i = 0; i < 256u && off + i < size; ++i) {
            const uint8_t c = ByteAt(off + i);
            if (c == 0u) return !outS.empty();
            if (c < 0x20u || c > 0x7Eu) return false;
            outS.push_back(static_cast<char>(c));
        }
        return false;
    }
};

// HPI SQSH LZ77 4KB-window decompressor (method == 1)
inline bool DecompressHpiLz77(const uint8_t* src, size_t srcLen, size_t expectedOut, std::vector<uint8_t>& out) {
    out.clear();
    out.reserve(expectedOut);
    uint8_t win[4096]{};
    uint32_t winPos = 1u;
    size_t pos = 0u;
    while (pos < srcLen && out.size() < expectedOut) {
        const uint8_t mask = src[pos++];
        for (int bit = 0; bit < 8 && out.size() < expectedOut; ++bit) {
            if (((mask >> bit) & 1u) == 0u) {
                if (pos >= srcLen) return false;
                const uint8_t b = src[pos++];
                out.push_back(b);
                win[winPos] = b;
                winPos = (winPos + 1u) & 0x0FFFu;
            } else {
                if (size_t(2) > srcLen - pos) return false;
                const uint16_t pair = ByteIO::RdU16LE(src + pos);
                pos += 2u;
                uint32_t dPtr = pair >> 4;
                if (dPtr == 0u) return out.size() == expectedOut;
                const uint32_t count = (pair & 0x0Fu) + 2u;
                for (uint32_t k = 0u; k < count && out.size() < expectedOut; ++k) {
                    const uint8_t b = win[dPtr];
                    out.push_back(b);
                    win[winPos] = b;
                    winPos = (winPos + 1u) & 0x0FFFu;
                    dPtr = (dPtr + 1u) & 0x0FFFu;
                }
            }
        }
    }
    return out.size() == expectedOut;
}

inline bool ExtractHpiFileData(
    const HpiReader& hr,
    uint32_t dataOff,
    uint32_t uncompSize,
    uint8_t compFlag,
    std::vector<uint8_t>& outBytes)
{
    outBytes.clear();
    if (uncompSize == 0u) return true;
    if (uncompSize > 128u * 1024u * 1024u) return false;
    if (compFlag == 0u) {
        outBytes.resize(uncompSize);
        return hr.ReadSlice(dataOff, outBytes.data(), uncompSize);
    }
    if (compFlag != 1u && compFlag != 2u) return false;

    const uint32_t numChunks = (uncompSize + 65535u) / 65536u;
    if (dataOff > hr.size || static_cast<uint64_t>(numChunks) * 4ULL > hr.size - dataOff) return false;

    std::vector<uint32_t> chunkSizes(numChunks);
    for (uint32_t c = 0u; c < numChunks; ++c) {
        if (!hr.ReadU32(dataOff + c * 4u, chunkSizes[c])) return false;
    }

    size_t chunkOff = dataOff + static_cast<size_t>(numChunks) * 4u;
    outBytes.reserve(uncompSize);

    for (uint32_t c = 0u; c < numChunks; ++c) {
        const uint32_t cSz = chunkSizes[c];
        if (cSz < 19u || chunkOff > hr.size || cSz > hr.size - chunkOff) return false;
        std::vector<uint8_t> chBuf(cSz);
        if (!hr.ReadSlice(chunkOff, chBuf.data(), cSz)) return false;
        chunkOff += cSz;

        if (std::memcmp(chBuf.data(), "SQSH", 4) != 0) return false;
        const uint8_t method   = chBuf[5u];
        const uint8_t encFlag  = chBuf[6u];
        const uint32_t compLen = ByteIO::RdU32LE(chBuf.data() + 7u);
        const uint32_t decLen  = ByteIO::RdU32LE(chBuf.data() + 11u);
        if (19ULL + compLen > cSz || decLen > 65536u) return false;

        uint8_t* pay = chBuf.data() + 19u;
        if (encFlag != 0u) {
            for (uint32_t x = 0u; x < compLen; ++x) {
                pay[x] = static_cast<uint8_t>((pay[x] - x) ^ x);
            }
        }

        std::vector<uint8_t> decChunk;
        if (method == 0u) {
            if (compLen < decLen) return false;
            decChunk.assign(pay, pay + decLen);
        } else if (method == 1u) {
            if (!DecompressHpiLz77(pay, compLen, decLen, decChunk)) return false;
        } else if (method == 2u) {
            if (!ZipDeflate::InflateZlib(pay, compLen, decChunk, 65536u)) return false;
        } else {
            return false;
        }
        outBytes.insert(outBytes.end(), decChunk.begin(), decChunk.end());
    }
    return outBytes.size() == uncompSize;
}

inline bool WalkHpiDir(
    const HpiReader& hr,
    uint32_t dirOff,
    const std::string& prefix,
    int depth,
    ArchiveSummaryInfo* outInfo,
    const std::wstring* normTarget,
    std::vector<uint8_t>* outBytes,
    bool& outExtracted)
{
    if (depth > 16) return false;
    uint32_t count = 0u, listOff = 0u;
    if (!hr.ReadU32(dirOff + 0u, count) || !hr.ReadU32(dirOff + 4u, listOff)) return false;
    if (count > 32768u || listOff > hr.size || static_cast<uint64_t>(count) * 9ULL > hr.size - listOff) return false;

    for (uint32_t i = 0u; i < count; ++i) {
        const size_t eo = static_cast<size_t>(listOff) + i * 9u;
        uint32_t nameOff = 0u, descOff = 0u;
        if (!hr.ReadU32(eo + 0u, nameOff) || !hr.ReadU32(eo + 4u, descOff)) return false;
        const uint8_t isDir = hr.ByteAt(eo + 8u);
        if (isDir > 1u) return false;

        std::string seg;
        if (!hr.ReadCString(nameOff, seg) || !GamePakCommon::IsSafeSegmentAscii(seg)) return false;
        const std::string curPath = prefix.empty() ? seg : (prefix + "/" + seg);

        if (isDir == 1u) {
            if (!WalkHpiDir(hr, descOff, curPath, depth + 1, outInfo, normTarget, outBytes, outExtracted)) return false;
            if (outExtracted) return true;
        } else {
            uint32_t fDataOff = 0u, fSize = 0u;
            if (descOff > hr.size || 9u > hr.size - descOff) return false;
            if (!hr.ReadU32(descOff + 0u, fDataOff) || !hr.ReadU32(descOff + 4u, fSize)) return false;
            const uint8_t compFlag = hr.ByteAt(descOff + 8u);
            if (compFlag > 2u || fDataOff > hr.size || (compFlag == 0u && fSize > hr.size - fDataOff)) return false;

            std::wstring wPath = ArchivePath::Normalize(PathUtils::Utf8ToWide(curPath));
            if (normTarget && outBytes) {
                if (DetailDiskAndGameArc::PathEqualsCI(wPath, *normTarget)) {
                    outExtracted = ExtractHpiFileData(hr, fDataOff, fSize, compFlag, *outBytes);
                    return outExtracted;
                }
            } else if (outInfo && outInfo->entries.size() < 100000u) {
                ArchiveItemEntry e{};
                e.pathInArchive     = std::move(wPath);
                e.name              = ArchivePath::BaseName(e.pathInArchive);
                e.uncompressedSize  = fSize;
                e.compressedSize    = fSize;
                e.rawDataOffset     = fDataOff;
                e.compressionMethod = (compFlag == 0u && hr.tKey == 0u) ? 0u : 8u;
                outInfo->entries.push_back(std::move(e));
            }
        }
    }
    return true;
}

inline bool ParseOrExtractHpi(
    const uint8_t* data,
    size_t size,
    ArchiveSummaryInfo* outInfo,
    const std::wstring* normTarget,
    std::vector<uint8_t>* outBytes)
{
    // "HAPI" (4B) + version (4B == 0x00010000; note "BANK" is TA savegame, also HPI v1) + dirSize (4B) + key (4B) + start (4B)
    if (!data || size < 28u || std::memcmp(data, "HAPI", 4) != 0) return false;
    const uint32_t ver = ByteIO::RdU32LE(data + 4u);
    if (ver != 0x00010000u && std::memcmp(data + 4u, "BANK", 4) != 0) return false;

    const uint32_t headerKey = ByteIO::RdU32LE(data + 12u);
    const uint32_t dirStart  = ByteIO::RdU32LE(data + 16u);
    if (dirStart < 20u || dirStart > size - 8u) return false;

    HpiReader hr;
    hr.data = data;
    hr.size = size;
    hr.tKey = (headerKey == 0u) ? 0u : ~((headerKey * 4u) | (headerKey >> 6));

    if (outInfo) outInfo->formatName = L"Total Annihilation HPI Archive (.hpi)";
    bool extracted = false;
    if (!WalkHpiDir(hr, dirStart, "", 0, outInfo, normTarget, outBytes, extracted)) return false;
    if (normTarget && outBytes) return extracted;
    if (!outInfo || outInfo->entries.empty()) return false;
    DetailDiskAndGameArc::FinalizeArchiveTotals(*outInfo);
    outInfo->valid = true;
    return true;
}

} // namespace DetailTaHpi

inline bool InspectTotalAnnihilationHpi(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    return DetailTaHpi::ParseOrExtractHpi(data, size, &outInfo, nullptr, nullptr);
}

inline bool ExtractTotalAnnihilationHpiEntry(
    const uint8_t* data,
    size_t size,
    const std::wstring& normTarget,
    std::vector<uint8_t>& outBytes)
{
    outBytes.clear();
    return DetailTaHpi::ParseOrExtractHpi(data, size, nullptr, &normTarget, &outBytes);
}

} // namespace Explorer2::Formats
