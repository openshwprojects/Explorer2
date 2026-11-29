#pragma once
// CriwareCpkArchive.h — CRI Middleware Common Package (.cpk — "CPK " + "@UTF") Inspector & Extractor

namespace Explorer2::Formats {

namespace DetailCriCpk {

struct UtfCell {
    uint64_t uVal = 0ULL;
    std::string sVal;
};

struct UtfTable {
    std::string name;
    std::vector<std::string> colNames;
    std::vector<std::vector<UtfCell>> rows;
};

inline bool ParseCriUtfTable(const uint8_t* tbl, size_t maxBytes, UtfTable& out) {
    out = {};
    // "@UTF" (4B) + tableSize (u32be): base of internal offsets is tbl + 8
    if (!tbl || maxBytes < 32u || std::memcmp(tbl, "@UTF", 4) != 0) return false;
    const uint32_t tblSz = ByteIO::RdU32BE(tbl + 4u);
    if (tblSz < 24u || tblSz > maxBytes - 8u) return false;

    const uint8_t* base = tbl + 8u;
    const uint16_t zeroOrVer = ByteIO::RdU16BE(base + 0u);
    uint32_t rowsOff = 0u, strOff = 0u, dataOff = 0u, nameOff = 0u, numRows = 0u;
    uint16_t numCols = 0u, rowStride = 0u;
    size_t schemaPos = 24u;
    if (zeroOrVer <= 1u) {
        // Standard CRI @UTF v0/v1 layout (offsets relative to base = tbl + 8)
        rowsOff   = ByteIO::RdU16BE(base + 2u);
        strOff    = ByteIO::RdU32BE(base + 4u);
        dataOff   = ByteIO::RdU32BE(base + 8u);
        nameOff   = ByteIO::RdU32BE(base + 12u);
        numCols   = ByteIO::RdU16BE(base + 16u);
        rowStride = ByteIO::RdU16BE(base + 18u);
        numRows   = ByteIO::RdU32BE(base + 20u);
        schemaPos = 24u;
    } else {
        // Legacy 32-bit rowsOff variant: [rowsOff:u32be][strOff:u32be][dataOff:u32be][nameOff:u32be][numCols:u16be][rowStride:u16be][numRows:u32be]
        rowsOff   = ByteIO::RdU32BE(base + 0u);
        strOff    = ByteIO::RdU32BE(base + 4u);
        dataOff   = ByteIO::RdU32BE(base + 8u);
        nameOff   = ByteIO::RdU32BE(base + 12u);
        numCols   = ByteIO::RdU16BE(base + 16u);
        rowStride = ByteIO::RdU16BE(base + 18u);
        numRows   = ByteIO::RdU32BE(base + 20u);
        schemaPos = 24u;
    }
    (void)dataOff;

    if (numCols > 256u || numRows > 250000u) return false;
    if (rowsOff > tblSz || strOff > tblSz || static_cast<uint64_t>(numRows) * rowStride > tblSz - rowsOff) return false;

    auto readStrAt = [&](uint32_t relStr) -> std::string {
        if (relStr >= tblSz - strOff) return {};
        const size_t absPos = strOff + relStr;
        size_t e = absPos;
        while (e < tblSz && base[e] != 0u && e - absPos < 1024u) ++e;
        return std::string(reinterpret_cast<const char*>(base + absPos), e - absPos);
    };

    out.name = readStrAt(nameOff);
    struct ColDef {
        uint8_t storage = 0u;
        uint8_t valType = 0u;
        UtfCell constCell{};
    };
    std::vector<ColDef> cols(numCols);
    out.colNames.resize(numCols);

    auto readTypedVal = [&](const uint8_t* p, size_t avail, uint8_t vt, size_t& adv, UtfCell& dst) -> bool {
        dst = {};
        switch (vt) {
        case 0x0u: case 0x1u: if (avail < 1u) return false; dst.uVal = p[0]; adv = 1u; return true;
        case 0x2u: case 0x3u: if (avail < 2u) return false; dst.uVal = ByteIO::RdU16BE(p); adv = 2u; return true;
        case 0x4u: case 0x5u: case 0x8u: if (avail < 4u) return false; dst.uVal = ByteIO::RdU32BE(p); adv = 4u; return true;
        case 0x6u: case 0x7u: if (avail < 8u) return false; dst.uVal = ByteIO::RdU64BE(p); adv = 8u; return true;
        case 0xAu:
            if (avail < 4u) return false;
            dst.uVal = ByteIO::RdU32BE(p);
            dst.sVal = readStrAt(static_cast<uint32_t>(dst.uVal));
            adv = 4u;
            return true;
        case 0xBu:
            if (avail < 8u) return false;
            dst.uVal = ByteIO::RdU32BE(p);
            adv = 8u;
            return true;
        default:
            return false;
        }
    };

    for (uint16_t c = 0u; c < numCols; ++c) {
        if (tblSz - schemaPos < 5u) return false;
        const uint8_t flags = base[schemaPos++];
        const uint32_t colNmOff = ByteIO::RdU32BE(base + schemaPos);
        schemaPos += 4u;
        out.colNames[c] = readStrAt(colNmOff);
        cols[c].storage = flags & 0xF0u;
        cols[c].valType = flags & 0x0Fu;
        if (cols[c].storage == 0x30u || cols[c].storage == 0x70u) {
            size_t adv = 0u;
            if (!readTypedVal(base + schemaPos, tblSz - schemaPos, cols[c].valType, adv, cols[c].constCell)) return false;
            schemaPos += adv;
        }
    }

    out.rows.resize(numRows);
    for (uint32_t r = 0u; r < numRows; ++r) {
        out.rows[r].resize(numCols);
        size_t rp = rowsOff + static_cast<size_t>(r) * rowStride;
        const size_t rowEnd = rp + rowStride;
        for (uint16_t c = 0u; c < numCols; ++c) {
            if (cols[c].storage == 0x50u) {
                size_t adv = 0u;
                if (!readTypedVal(base + rp, rowEnd - rp, cols[c].valType, adv, out.rows[r][c])) return false;
                rp += adv;
            } else if (cols[c].storage == 0x30u || cols[c].storage == 0x70u) {
                out.rows[r][c] = cols[c].constCell;
            }
        }
    }
    return true;
}

inline int FindColCI(const UtfTable& t, std::string_view name) {
    for (size_t i = 0; i < t.colNames.size(); ++i) {
        if (ReaderText::AsciiEqCI(t.colNames[i], name)) return static_cast<int>(i);
    }
    return -1;
}

// CRI Middleware "CRILAYLA" reverse-bitstream LZSS decompressor
inline bool DecompressCriLayla(const uint8_t* src, size_t srcLen, std::vector<uint8_t>& outBytes) {
    if (!src || srcLen < 16u || std::memcmp(src, "CRILAYLA", 8) != 0) return false;
    const uint32_t uncompBodySz = ByteIO::RdU32LE(src + 8u);
    const uint32_t compStreamSz = ByteIO::RdU32LE(src + 12u);
    if (uncompBodySz > 128u * 1024u * 1024u || 16ULL + compStreamSz + 256ULL > srcLen) return false;

    const size_t totalOut = static_cast<size_t>(uncompBodySz) + 256u;
    outBytes.assign(totalOut, 0u);
    // First 256 bytes of uncompressed file are stored verbatim right after the compressed stream!
    std::memcpy(outBytes.data(), src + 16u + compStreamSz, 256u);

    size_t bitByteIdx = 16u + compStreamSz;
    uint32_t bitBuf = 0u;
    int bitsLeft = 0;
    auto getBits = [&](int n) -> uint32_t {
        uint32_t res = 0u;
        for (int i = 0; i < n; ++i) {
            if (bitsLeft == 0) {
                if (bitByteIdx <= 16u) return 0u;
                bitBuf = src[--bitByteIdx];
                bitsLeft = 8;
            }
            res = (res << 1) | ((bitBuf >> (bitsLeft - 1)) & 1u);
            --bitsLeft;
        }
        return res;
    };

    size_t dstPos = totalOut;
    while (dstPos > 256u) {
        if (getBits(1) != 0u) {
            const size_t backOff = dstPos + getBits(13) + 3u;
            size_t matchLen = 3u;
            static constexpr int kVleBits[4] = { 2, 3, 5, 8 };
            for (int step = 0; ; ++step) {
                const int bw = kVleBits[std::min(step, 3)];
                const uint32_t maxV = (1u << bw) - 1u;
                const uint32_t v = getBits(bw);
                matchLen += v;
                if (v != maxV) break;
                if (matchLen > totalOut) return false;
            }
            if (backOff > totalOut) return false;
            for (size_t k = 0; k < matchLen && dstPos > 256u; ++k) {
                --dstPos;
                outBytes[dstPos] = outBytes[backOff - 1u - k];
            }
        } else {
            outBytes[--dstPos] = static_cast<uint8_t>(getBits(8));
        }
    }
    return true;
}

} // namespace DetailCriCpk

inline bool InspectCriwareCpkArchive(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    using namespace DetailCriCpk;
    if (!data || size < 64u || std::memcmp(data, "CPK ", 4) != 0 || std::memcmp(data + 16u, "@UTF", 4) != 0) {
        return false;
    }

    UtfTable hdrTbl;
    if (!ParseCriUtfTable(data + 16u, size - 16u, hdrTbl) || hdrTbl.rows.empty()) return false;

    const int cTocOff  = FindColCI(hdrTbl, "TocOffset");
    const int cContOff = FindColCI(hdrTbl, "ContentOffset");
    if (cTocOff < 0) return false;

    const uint64_t tocOff  = hdrTbl.rows[0][static_cast<size_t>(cTocOff)].uVal;
    const uint64_t contOff = (cContOff >= 0) ? hdrTbl.rows[0][static_cast<size_t>(cContOff)].uVal : 0ULL;
    if (tocOff < 32ULL || tocOff > size - 32u || std::memcmp(data + tocOff, "TOC ", 4) != 0) return false;
    if (std::memcmp(data + tocOff + 16u, "@UTF", 4) != 0) return false;

    UtfTable tocTbl;
    if (!ParseCriUtfTable(data + tocOff + 16u, size - static_cast<size_t>(tocOff) - 16u, tocTbl)) return false;

    const int cDir  = FindColCI(tocTbl, "DirName");
    const int cFile = FindColCI(tocTbl, "FileName");
    const int cFSz  = FindColCI(tocTbl, "FileSize");
    const int cESz  = FindColCI(tocTbl, "ExtractSize");
    const int cFOff = FindColCI(tocTbl, "FileOffset");
    if (cFile < 0 || cFSz < 0 || cFOff < 0) return false;

    outInfo.formatName = L"CRI Middleware CPK Archive (.cpk)";

    for (const auto& r : tocTbl.rows) {
        const std::string& dir  = (cDir >= 0) ? r[static_cast<size_t>(cDir)].sVal : std::string{};
        const std::string& fn   = r[static_cast<size_t>(cFile)].sVal;
        if (fn.empty()) continue;
        const std::string rel = dir.empty() ? fn : (dir + "/" + fn);
        std::string cleanRel;
        if (!GamePakCommon::SanitizeRelativeArchivePath(rel, cleanRel)) continue;

        const uint64_t compSz   = r[static_cast<size_t>(cFSz)].uVal;
        const uint64_t uncompSz = (cESz >= 0 && r[static_cast<size_t>(cESz)].uVal > 0ULL) ? r[static_cast<size_t>(cESz)].uVal : compSz;
        const uint64_t relOff   = r[static_cast<size_t>(cFOff)].uVal;
        uint64_t baseOff = tocOff;
        if (contOff > 0ULL && contOff < size) {
            if (contOff < tocOff || relOff < contOff - tocOff) {
                baseOff = contOff;
            }
        }
        if (relOff > size - baseOff || compSz > size - baseOff - relOff) return false;
        const uint64_t absOff   = baseOff + relOff;

        ArchiveItemEntry e{};
        e.pathInArchive     = ArchivePath::Normalize(PathUtils::Utf8ToWide(cleanRel));
        e.name              = ArchivePath::BaseName(e.pathInArchive);
        e.compressedSize    = compSz;
        e.uncompressedSize  = uncompSz;
        e.rawDataOffset     = absOff;
        e.compressionMethod = (compSz != uncompSz || (compSz >= 16u && std::memcmp(data + absOff, "CRILAYLA", 8) == 0)) ? 1u : 0u;
        outInfo.entries.push_back(std::move(e));
    }

    if (outInfo.entries.empty()) return false;
    DetailDiskAndGameArc::FinalizeArchiveTotals(outInfo);
    outInfo.valid = true;
    return true;
}

inline bool ExtractCriwareCpkEntry(
    const uint8_t* data,
    size_t size,
    const std::wstring& normTarget,
    std::vector<uint8_t>& outBytes)
{
    outBytes.clear();
    ArchiveSummaryInfo info;
    if (!InspectCriwareCpkArchive(data, size, info)) return false;
    for (const auto& e : info.entries) {
        if (!e.isDirectory && DetailDiskAndGameArc::PathEqualsCI(e.pathInArchive, normTarget)) {
            if (e.rawDataOffset > size || e.compressedSize > size - e.rawDataOffset) return false;
            const uint8_t* p = data + static_cast<size_t>(e.rawDataOffset);
            const size_t cSz = static_cast<size_t>(e.compressedSize);
            if (cSz >= 16u && std::memcmp(p, "CRILAYLA", 8) == 0) {
                return DetailCriCpk::DecompressCriLayla(p, cSz, outBytes);
            }
            if (e.compressionMethod == 0u) {
                outBytes.assign(p, p + cSz);
                return true;
            }
            return false;
        }
    }
    return false;
}

} // namespace Explorer2::Formats
