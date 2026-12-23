#pragma once

namespace SqliteDetail {

// loads (ByteIO.h)
inline uint16_t RdBE16(const uint8_t* p) { return ::Explorer2::ByteIO::RdU16BE(p); }

inline uint32_t RdBE32(const uint8_t* p) { return ::Explorer2::ByteIO::RdU32BE(p); }

inline uint64_t RdBE64(const uint8_t* p) { return ::Explorer2::ByteIO::RdU64BE(p); }

inline uint32_t RdLE32(const uint8_t* p) { return ::Explorer2::ByteIO::RdU32LE(p); }

inline double RdF64Endian(const uint8_t* p, bool littleEndian) {
    uint8_t b[8];
    if (littleEndian) {
        std::memcpy(b, p, 8);
    } else {
        for (int i = 0; i < 8; ++i) b[i] = p[7 - i];
    }
    double d = 0.0;
    std::memcpy(&d, b, 8);
    return d;
}

// SQLite 9-byte big-endian variable-length integer
inline bool ReadVarint(const uint8_t* data, size_t size, size_t& pos, uint64_t& outVal) {
    outVal = 0;
    for (int i = 0; i < 8; ++i) {
        if (pos >= size) return false;
        uint8_t b = data[pos++];
        outVal = (outVal << 7) | static_cast<uint64_t>(b & 0x7Fu);
        if ((b & 0x80u) == 0) return true;
    }
    if (pos >= size) return false;
    outVal = (outVal << 8) | static_cast<uint64_t>(data[pos++]);
    return true;
}

inline std::wstring DecodeSqliteText(const uint8_t* p, size_t len, uint32_t textEnc) {
    if (len == 0) return L"";
    if (textEnc == 2) { // UTF-16LE
        std::wstring w;
        w.reserve(len / 2);
        for (size_t i = 0; i + 1 < len; i += 2) {
            wchar_t wc = static_cast<wchar_t>(p[i] | (static_cast<uint16_t>(p[i + 1]) << 8));
            if (wc == 0) break;
            w.push_back(wc);
        }
        return w;
    }
    if (textEnc == 3) { // UTF-16BE
        std::wstring w;
        w.reserve(len / 2);
        for (size_t i = 0; i + 1 < len; i += 2) {
            wchar_t wc = static_cast<wchar_t>((static_cast<uint16_t>(p[i]) << 8) | p[i + 1]);
            if (wc == 0) break;
            w.push_back(wc);
        }
        return w;
    }
    return PathUtils::Utf8ToWide(std::string_view(reinterpret_cast<const char*>(p), len));
}

inline std::wstring FormatDoubleClean(double v) {
    if (!std::isfinite(v)) return L"NaN";
    wchar_t buf[64] = {};
    swprintf_s(buf, L"%.12g", v);
    return buf;
}

// Decodes OGC GeoPackage Binary Geometry ('G','P' header + WKB)
inline bool DecodeGeoPackageBlob(
    const uint8_t* blob,
    size_t len,
    std::wstring& outWktSummary,
    std::vector<GpsTrackPoint>& ioGeoPoints,
    const std::wstring& rowLabel)
{
    if (len < 8 || blob[0] != 'G' || blob[1] != 'P') return false;
    uint8_t flags = blob[3];
    bool hdrLE = (flags & 0x01u) != 0;
    uint8_t envInd = (flags >> 1) & 0x07u;
    bool isEmpty = (flags & 0x10u) != 0;
    if (envInd > 4) return false;

    static const size_t kEnvBytes[5] = { 0, 32, 48, 48, 64 };
    size_t wkbOff = 8 + kEnvBytes[envInd];
    if (wkbOff > len) return false;

    auto pushPt = [&](double x, double y, double z) {
        if (!std::isfinite(x) || !std::isfinite(y)) return;
        if (std::fabs(y) <= 90.0 && std::fabs(x) <= 180.0 && ioGeoPoints.size() < 20000) {
            GpsTrackPoint gp;
            gp.lat = y;
            gp.lon = x;
            gp.elevM = std::isfinite(z) ? static_cast<float>(z) : 0.0f;
            gp.label = rowLabel;
            ioGeoPoints.push_back(std::move(gp));
        }
    };

    if (isEmpty || wkbOff == len) {
        if (envInd >= 1 && len >= 40) {
            double minX = RdF64Endian(blob + 8, hdrLE);
            double maxX = RdF64Endian(blob + 16, hdrLE);
            double minY = RdF64Endian(blob + 24, hdrLE);
            double maxY = RdF64Endian(blob + 32, hdrLE);
            pushPt((minX + maxX) * 0.5, (minY + maxY) * 0.5, 0.0);
        }
        outWktSummary = L"GEOMETRY EMPTY";
        return true;
    }

    // Recursive WKB reader
    size_t pos = wkbOff;
    size_t totalPts = 0;
    double firstX = 0.0, firstY = 0.0;
    uint32_t rootBaseType = 0;

    auto parseWkb = [&](auto& self, int depth) -> bool {
        if (depth > 8 || pos + 5 > len) return false;
        bool le = (blob[pos++] != 0);
        auto rdU32 = [&]() -> uint32_t {
            uint32_t v = le ? RdLE32(blob + pos) : RdBE32(blob + pos);
            pos += 4;
            return v;
        };
        uint32_t rawType = rdU32();
        bool hasZ = (rawType & 0x80000000u) != 0 || ((rawType / 1000u) == 1u) || ((rawType / 1000u) == 3u);
        bool hasM = (rawType & 0x40000000u) != 0 || ((rawType / 1000u) == 2u) || ((rawType / 1000u) == 3u);
        if (rawType & 0x20000000u) { // EWKB SRID flag
            if (pos + 4 > len) return false;
            pos += 4;
        }
        uint32_t baseType = (rawType & 0x0FFFFFFFu) % 1000u;
        if (depth == 0) rootBaseType = baseType;
        size_t coordStride = 16 + (hasZ ? 8 : 0) + (hasM ? 8 : 0);

        auto readCoordSeq = [&](uint32_t count) -> bool {
            if (count > (len - pos) / coordStride) return false;
            for (uint32_t i = 0; i < count; ++i) {
                double x = RdF64Endian(blob + pos, le);
                double y = RdF64Endian(blob + pos + 8, le);
                double z = hasZ ? RdF64Endian(blob + pos + 16, le) : 0.0;
                pos += coordStride;
                if (totalPts == 0) { firstX = x; firstY = y; }
                ++totalPts;
                pushPt(x, y, z);
            }
            return true;
        };

        if (baseType == 1) { // Point
            return readCoordSeq(1);
        }
        if (baseType == 2) { // LineString
            if (pos + 4 > len) return false;
            uint32_t n = rdU32();
            return readCoordSeq(n);
        }
        if (baseType == 3) { // Polygon
            if (pos + 4 > len) return false;
            uint32_t rings = rdU32();
            if (rings > 65536) return false;
            for (uint32_t r = 0; r < rings; ++r) {
                if (pos + 4 > len) return false;
                uint32_t n = rdU32();
                if (!readCoordSeq(n)) return false;
            }
            return true;
        }
        if (baseType >= 4 && baseType <= 7) { // Multi* / GeometryCollection
            if (pos + 4 > len) return false;
            uint32_t geoms = rdU32();
            if (geoms > 65536) return false;
            for (uint32_t g = 0; g < geoms; ++g) {
                if (!self(self, depth + 1)) return false;
            }
            return true;
        }
        return false;
    };

    if (!parseWkb(parseWkb, 0)) return false;

    wchar_t buf[128] = {};
    if (rootBaseType == 1 && totalPts >= 1) {
        swprintf_s(buf, L"POINT(%.6f, %.6f)", firstX, firstY);
    } else if (rootBaseType == 2) {
        swprintf_s(buf, L"LINESTRING(%zu pts, start %.5f, %.5f)", totalPts, firstX, firstY);
    } else if (rootBaseType == 3) {
        swprintf_s(buf, L"POLYGON(%zu vertices, %.5f, %.5f)", totalPts, firstX, firstY);
    } else {
        swprintf_s(buf, L"GEOMETRY(type=%u, %zu pts)", rootBaseType, totalPts);
    }
    outWktSummary = buf;
    return true;
}

struct SqliteDecodedCell {
    uint64_t serialType = 0;
    int64_t intVal = 0;
    std::wstring text;
    const uint8_t* blobPtr = nullptr;
    size_t blobLen = 0;
};

struct SqliteDecodedRow {
    int64_t rowid = 0;
    std::vector<uint8_t> overflowBuf; // Backing buffer when cell spans overflow pages
    std::vector<SqliteDecodedCell> cols;
};

// The database's pages: the bytes the reader was handed, and for a database larger than those, the file itself,
// read a page at a time when the B-tree walk gets there (it visits a few hundred pages at most)
class SqlitePager {
public:
    SqlitePager(SourceBytes& src, uint32_t pageSize) : m_src(src), m_pageSize(pageSize) {}

    // Page n (1-based), or nullptr; len is the page size, or less for a short last page
    const uint8_t* Page(uint32_t n, size_t& len) {
        if (n == 0) return nullptr;
        const uint64_t start = static_cast<uint64_t>(n - 1) * m_pageSize;
        if (start >= m_src.Size()) return nullptr;
        len = static_cast<size_t>(std::min<uint64_t>(m_pageSize, m_src.Size() - start));
        if (start + len <= m_src.HeadSize()) {
            std::vector<uint8_t> unused; // (a range of the handed bytes comes back as a pointer into them)
            return m_src.Read(start, len, unused);
        }
        auto it = m_cache.find(n);
        if (it != m_cache.end()) return it->second.data;
        if (m_cache.size() >= 16384) return nullptr; // 64 MB of 4 KB pages read from the file
        CachedPage& page = m_cache[n];
        page.data = m_src.Read(start, len, page.bytes);
        return page.data;
    }

private:
    struct CachedPage {
        std::vector<uint8_t> bytes; // filled when the page was read from the file
        const uint8_t* data = nullptr;
    };
    SourceBytes& m_src;
    uint32_t m_pageSize;
    std::unordered_map<uint32_t, CachedPage> m_cache; // node-based: page pointers stay valid
};

inline bool AssembleCellPayload(
    SqlitePager& pager,
    uint32_t usableSize,
    const uint8_t* page,
    size_t inlineOff,
    size_t pageEnd,
    uint64_t payloadLen,
    const uint8_t*& outPtr,
    size_t& outLen,
    std::vector<uint8_t>& scratchBuf,
    bool indexPage = false)
{
    if (payloadLen == 0) {
        outPtr = page;
        outLen = 0;
        return true;
    }
    // the most a cell keeps on its own page: U-35 on table leaves, ((U-12)*64/255)-23 on index pages
    const uint32_t X = indexPage ? (((usableSize - 12) * 64 / 255) - 23)
                                 : ((usableSize > 35) ? (usableSize - 35) : usableSize);
    const uint32_t M = ((usableSize - 12) * 32 / 255) - 23;
    const size_t maxCap = 256 * 1024;
    const size_t wanted = static_cast<size_t>(std::min<uint64_t>(payloadLen, maxCap));

    if (payloadLen <= X) {
        if (inlineOff >= pageEnd) return false;
        size_t avail = std::min(wanted, pageEnd - inlineOff);
        outPtr = page + inlineOff;
        outLen = avail;
        return true;
    }

    uint64_t K = M + ((payloadLen - M) % (usableSize - 4));
    size_t inPage = static_cast<size_t>((K <= X) ? K : M);
    if (inlineOff + inPage + 4 > pageEnd) {
        if (inlineOff >= pageEnd) return false;
        outPtr = page + inlineOff;
        outLen = std::min(wanted, pageEnd - inlineOff);
        return true;
    }

    scratchBuf.clear();
    scratchBuf.reserve(wanted);
    size_t firstTake = std::min(inPage, wanted);
    scratchBuf.insert(scratchBuf.end(), page + inlineOff, page + inlineOff + firstTake);

    uint32_t ovPage = RdBE32(page + inlineOff + inPage);
    std::set<uint32_t> visitedOv;
    size_t steps = 0;
    while (ovPage >= 2 && scratchBuf.size() < wanted && steps++ < 1024) {
        if (!visitedOv.insert(ovPage).second) break;
        size_t ovLen = 0;
        const uint8_t* ov = pager.Page(ovPage, ovLen);
        size_t ovEnd = std::min<size_t>(ovLen, usableSize);
        if (!ov || ovEnd <= 4) break;
        uint32_t nextOv = RdBE32(ov);
        size_t take = std::min(ovEnd - 4, wanted - scratchBuf.size());
        scratchBuf.insert(scratchBuf.end(), ov + 4, ov + 4 + take);
        ovPage = nextOv;
    }
    outPtr = scratchBuf.data();
    outLen = scratchBuf.size();
    return true;
}

inline bool DecodeRecordPayload(
    const uint8_t* payload,
    size_t payloadLen,
    uint32_t textEnc,
    std::vector<SqliteDecodedCell>& outCols)
{
    outCols.clear();
    if (payloadLen == 0) return false;
    size_t hpos = 0;
    uint64_t hdrSize = 0;
    if (!ReadVarint(payload, payloadLen, hpos, hdrSize) || hdrSize == 0 || hdrSize > payloadLen) {
        return false;
    }

    std::vector<uint64_t> serialTypes;
    serialTypes.reserve(16);
    while (hpos < hdrSize && serialTypes.size() < 512) {
        uint64_t st = 0;
        if (!ReadVarint(payload, static_cast<size_t>(hdrSize), hpos, st)) break;
        serialTypes.push_back(st);
    }

    size_t bpos = static_cast<size_t>(hdrSize);
    outCols.reserve(serialTypes.size());
    for (uint64_t st : serialTypes) {
        SqliteDecodedCell cell;
        cell.serialType = st;
        if (st == 0) {
            cell.text = L"NULL";
        } else if (st == 1 && bpos + 1 <= payloadLen) {
            int8_t v = static_cast<int8_t>(payload[bpos]);
            bpos += 1;
            cell.intVal = v;
            cell.text = std::to_wstring(v);
        } else if (st == 2 && bpos + 2 <= payloadLen) {
            int16_t v = static_cast<int16_t>(RdBE16(payload + bpos));
            bpos += 2;
            cell.intVal = v;
            cell.text = std::to_wstring(v);
        } else if (st == 3 && bpos + 3 <= payloadLen) {
            int32_t u = (static_cast<int32_t>(payload[bpos]) << 16) |
                        (static_cast<int32_t>(payload[bpos + 1]) << 8) |
                        static_cast<int32_t>(payload[bpos + 2]);
            if (u & 0x00800000) u |= ~0x00FFFFFF;
            bpos += 3;
            cell.intVal = u;
            cell.text = std::to_wstring(u);
        } else if (st == 4 && bpos + 4 <= payloadLen) {
            int32_t v = static_cast<int32_t>(RdBE32(payload + bpos));
            bpos += 4;
            cell.intVal = v;
            cell.text = std::to_wstring(v);
        } else if (st == 5 && bpos + 6 <= payloadLen) {
            uint64_t u = (static_cast<uint64_t>(RdBE16(payload + bpos)) << 32) |
                         static_cast<uint64_t>(RdBE32(payload + bpos + 2));
            if (u & (1ULL << 47)) u |= 0xFFFF000000000000ULL;
            int64_t v = static_cast<int64_t>(u);
            bpos += 6;
            cell.intVal = v;
            cell.text = std::to_wstring(v);
        } else if (st == 6 && bpos + 8 <= payloadLen) {
            int64_t v = static_cast<int64_t>(RdBE64(payload + bpos));
            bpos += 8;
            cell.intVal = v;
            cell.text = std::to_wstring(v);
        } else if (st == 7 && bpos + 8 <= payloadLen) {
            double d = RdF64Endian(payload + bpos, false);
            bpos += 8;
            cell.text = FormatDoubleClean(d);
        } else if (st == 8) {
            cell.intVal = 0;
            cell.text = L"0";
        } else if (st == 9) {
            cell.intVal = 1;
            cell.text = L"1";
        } else if (st >= 12 && (st & 1ULL) == 0) {
            size_t blen = static_cast<size_t>((st - 12) / 2);
            size_t avail = (bpos <= payloadLen) ? std::min(blen, payloadLen - bpos) : 0;
            cell.blobPtr = payload + bpos;
            cell.blobLen = avail;
            bpos += avail;
            static const wchar_t kHex[] = L"0123456789ABCDEF";
            std::wstring hex = L"<BLOB " + std::to_wstring(blen) + L" B";
            if (avail > 0) {
                hex += L": ";
                size_t show = std::min<size_t>(avail, 12);
                for (size_t i = 0; i < show; ++i) {
                    if (i) hex.push_back(L' ');
                    hex.push_back(kHex[cell.blobPtr[i] >> 4]);
                    hex.push_back(kHex[cell.blobPtr[i] & 0x0F]);
                }
                if (avail > show) hex += L"...";
            }
            hex.push_back(L'>');
            cell.text = std::move(hex);
        } else if (st >= 13 && (st & 1ULL) == 1) {
            size_t slen = static_cast<size_t>((st - 13) / 2);
            size_t avail = (bpos <= payloadLen) ? std::min(slen, payloadLen - bpos) : 0;
            cell.text = DecodeSqliteText(payload + bpos, avail, textEnc);
            bpos += avail;
        } else {
            break;
        }
        outCols.push_back(std::move(cell));
    }
    return true;
}

inline void WalkTableBTree(
    SqlitePager& pager,
    uint32_t pageNum,
    uint32_t pageSize,
    uint32_t usableSize,
    uint32_t textEnc,
    size_t maxRows,
    std::set<uint32_t>& visitedPages,
    std::vector<SqliteDecodedRow>& outRows)
{
    if (pageNum == 0 || outRows.size() >= maxRows || visitedPages.size() > 8192) return;
    if (!visitedPages.insert(pageNum).second) return;

    size_t pageEnd = 0;
    const uint8_t* page = pager.Page(pageNum, pageEnd);
    if (!page) return;
    const size_t hdrOff = (pageNum == 1) ? 100 : 0;
    if (hdrOff + 8 > pageEnd) return;
    auto cellOffset = [&](size_t ptrArr, uint16_t i) -> size_t {
        uint16_t cellRel = RdBE16(page + ptrArr + static_cast<size_t>(i) * 2);
        return (cellRel == 0 && pageSize == 65536) ? 65536 : cellRel;
    };

    uint8_t pageType = page[hdrOff];
    uint16_t numCells = RdBE16(page + hdrOff + 3);

    if (pageType == 0x05) { // Table Interior B-Tree Page
        if (hdrOff + 12 > pageEnd) return;
        uint32_t rightMostChild = RdBE32(page + hdrOff + 8);
        size_t ptrArr = hdrOff + 12;
        for (uint16_t i = 0; i < numCells && outRows.size() < maxRows; ++i) {
            if (ptrArr + static_cast<size_t>(i) * 2 + 2 > pageEnd) break;
            size_t cellOff = cellOffset(ptrArr, i);
            if (cellOff + 4 > pageEnd) continue;
            uint32_t leftChild = RdBE32(page + cellOff);
            WalkTableBTree(pager, leftChild, pageSize, usableSize, textEnc, maxRows, visitedPages, outRows);
        }
        if (outRows.size() < maxRows) {
            WalkTableBTree(pager, rightMostChild, pageSize, usableSize, textEnc, maxRows, visitedPages, outRows);
        }
    } else if (pageType == 0x0D) { // Table Leaf B-Tree Page
        size_t ptrArr = hdrOff + 8;
        for (uint16_t i = 0; i < numCells && outRows.size() < maxRows; ++i) {
            if (ptrArr + static_cast<size_t>(i) * 2 + 2 > pageEnd) break;
            size_t cellOff = cellOffset(ptrArr, i);
            if (cellOff >= pageEnd) continue;

            size_t cpos = cellOff;
            uint64_t payloadBytes = 0;
            uint64_t rowidU = 0;
            if (!ReadVarint(page, pageEnd, cpos, payloadBytes)) continue;
            if (!ReadVarint(page, pageEnd, cpos, rowidU)) continue;

            SqliteDecodedRow row;
            row.rowid = static_cast<int64_t>(rowidU);
            const uint8_t* payloadPtr = nullptr;
            size_t payloadActual = 0;
            if (!AssembleCellPayload(pager, usableSize, page, cpos, pageEnd, payloadBytes,
                                     payloadPtr, payloadActual, row.overflowBuf)) {
                continue;
            }
            if (DecodeRecordPayload(payloadPtr, payloadActual, textEnc, row.cols)) {
                outRows.push_back(std::move(row));
            }
        }
    }
}

// A WITHOUT ROWID table is kept in an index b-tree (pages 0x02 / 0x0A): every cell holds a whole row, the cells
// of interior pages too, which come between the rows of their left child and the next one
inline void WalkIndexBTree(
    SqlitePager& pager,
    uint32_t pageNum,
    uint32_t pageSize,
    uint32_t usableSize,
    uint32_t textEnc,
    size_t maxRows,
    std::set<uint32_t>& visitedPages,
    std::vector<SqliteDecodedRow>& outRows)
{
    if (pageNum == 0 || outRows.size() >= maxRows || visitedPages.size() > 8192) return;
    if (!visitedPages.insert(pageNum).second) return;

    size_t pageEnd = 0;
    const uint8_t* page = pager.Page(pageNum, pageEnd);
    if (!page) return;
    const size_t hdrOff = (pageNum == 1) ? 100 : 0;
    if (hdrOff + 8 > pageEnd) return;
    const uint8_t pageType = page[hdrOff];
    if (pageType != 0x02 && pageType != 0x0A) return;
    const bool interior = (pageType == 0x02);
    if (interior && hdrOff + 12 > pageEnd) return;
    const uint16_t numCells = RdBE16(page + hdrOff + 3);
    const size_t ptrArr = hdrOff + (interior ? 12 : 8);

    auto emitRow = [&](size_t cpos) {
        uint64_t payloadBytes = 0;
        if (!ReadVarint(page, pageEnd, cpos, payloadBytes)) return;
        SqliteDecodedRow row;
        row.rowid = static_cast<int64_t>(outRows.size() + 1);
        const uint8_t* payloadPtr = nullptr;
        size_t payloadActual = 0;
        if (!AssembleCellPayload(pager, usableSize, page, cpos, pageEnd, payloadBytes,
                                 payloadPtr, payloadActual, row.overflowBuf, true)) {
            return;
        }
        if (DecodeRecordPayload(payloadPtr, payloadActual, textEnc, row.cols)) {
            outRows.push_back(std::move(row));
        }
    };

    for (uint16_t i = 0; i < numCells && outRows.size() < maxRows; ++i) {
        if (ptrArr + static_cast<size_t>(i) * 2 + 2 > pageEnd) break;
        const uint16_t cellRel = RdBE16(page + ptrArr + static_cast<size_t>(i) * 2);
        const size_t cellOff = (cellRel == 0 && pageSize == 65536) ? 65536 : cellRel;
        if (interior) {
            if (cellOff + 4 > pageEnd) continue;
            WalkIndexBTree(pager, RdBE32(page + cellOff), pageSize, usableSize, textEnc, maxRows, visitedPages, outRows);
            if (outRows.size() < maxRows) emitRow(cellOff + 4);
        } else {
            if (cellOff >= pageEnd) continue;
            emitRow(cellOff);
        }
    }
    if (interior && outRows.size() < maxRows) {
        WalkIndexBTree(pager, RdBE32(page + hdrOff + 8), pageSize, usableSize, textEnc, maxRows, visitedPages, outRows);
    }
}

// Parses column names and detects INTEGER PRIMARY KEY rowid alias from CREATE TABLE DDL; also tells a WITHOUT ROWID
// table and its primary key columns (in key order), which its records store first
inline void ParseCreateTableColumns(
    const std::wstring& sql,
    std::vector<std::wstring>& outColNames,
    int& outRowidAliasCol,
    bool* outWithoutRowid = nullptr,
    std::vector<int>* outPkCols = nullptr)
{
    outColNames.clear();
    outRowidAliasCol = -1;
    if (outWithoutRowid) *outWithoutRowid = false;
    if (outPkCols) outPkCols->clear();
    std::vector<std::wstring> pkNames;

    // Find opening '(' of column list outside quotes
    size_t openP = std::wstring::npos;
    wchar_t quote = 0;
    for (size_t i = 0; i < sql.size(); ++i) {
        wchar_t c = sql[i];
        if (quote) {
            if (c == quote || (quote == L'[' && c == L']')) quote = 0;
            continue;
        }
        if (c == L'\'' || c == L'"' || c == L'`' || c == L'[') { quote = c; continue; }
        if (c == L'(') { openP = i; break; }
    }
    if (openP == std::wstring::npos) return;

    int depth = 1;
    size_t closeP = openP + 1;
    quote = 0;
    for (; closeP < sql.size(); ++closeP) {
        wchar_t c = sql[closeP];
        if (quote) {
            if (c == quote || (quote == L'[' && c == L']')) quote = 0;
            continue;
        }
        if (c == L'\'' || c == L'"' || c == L'`' || c == L'[') { quote = c; continue; }
        if (c == L'(') ++depth;
        else if (c == L')') {
            if (--depth == 0) break;
        }
    }
    if (closeP <= openP + 1) return;

    if (outWithoutRowid && closeP < sql.size()) {
        const std::wstring tail = PathUtils::ToUpper(sql.substr(closeP + 1));
        const size_t w = tail.find(L"WITHOUT");
        if (w != std::wstring::npos) {
            size_t r = w + 7;
            while (r < tail.size() && tail[r] <= L' ') ++r;
            if (tail.compare(r, 5, L"ROWID") == 0) *outWithoutRowid = true;
        }
    }
    // names in "PRIMARY KEY (a, "b" COLLATE NOCASE DESC)"
    auto readKeyList = [&](const std::wstring& item) {
        const size_t lp = item.find(L'('), rp = item.rfind(L')');
        if (lp == std::wstring::npos || rp == std::wstring::npos || rp <= lp) return;
        const std::wstring list = item.substr(lp + 1, rp - lp - 1);
        size_t st = 0;
        for (size_t i = 0; i <= list.size(); ++i) {
            if (i < list.size() && list[i] != L',') continue;
            std::wstring part = PathUtils::Trim(list.substr(st, i - st));
            st = i + 1;
            if (part.empty()) continue;
            std::wstring nm;
            if (part[0] == L'"' || part[0] == L'`' || part[0] == L'[') {
                const wchar_t endQ = (part[0] == L'[') ? L']' : part[0];
                const size_t q = part.find(endQ, 1);
                nm = part.substr(1, (q == std::wstring::npos ? part.size() : q) - 1);
            } else {
                size_t e = 0;
                while (e < part.size() && part[e] > L' ' && part[e] != L'(') ++e;
                nm = part.substr(0, e);
            }
            if (!nm.empty()) pkNames.push_back(nm);
        }
    };

    std::wstring body = sql.substr(openP + 1, closeP - openP - 1);
    std::vector<std::wstring> items;
    size_t segStart = 0;
    depth = 0;
    quote = 0;
    for (size_t i = 0; i <= body.size(); ++i) {
        if (i == body.size() || (body[i] == L',' && depth == 0 && quote == 0)) {
            items.push_back(body.substr(segStart, i - segStart));
            segStart = i + 1;
            continue;
        }
        wchar_t c = body[i];
        if (quote) {
            if (c == quote || (quote == L'[' && c == L']')) quote = 0;
            continue;
        }
        if (c == L'\'' || c == L'"' || c == L'`' || c == L'[') { quote = c; continue; }
        if (c == L'(') ++depth;
        else if (c == L')' && depth > 0) --depth;
    }

    auto nextWordUpper = [](std::wstring_view s, size_t& p) -> std::wstring {
        while (p < s.size() && (s[p] <= L' ')) ++p;
        size_t st = p;
        while (p < s.size() && ((s[p] >= L'A' && s[p] <= L'Z') || (s[p] >= L'a' && s[p] <= L'z') ||
               (s[p] >= L'0' && s[p] <= L'9') || s[p] == L'_')) {
            ++p;
        }
        return PathUtils::ToUpper(s.substr(st, p - st));
    };

    for (const auto& rawItem : items) {
        std::wstring s = PathUtils::Trim(rawItem);
        // Strip leading SQL line comments
        while (s.rfind(L"--", 0) == 0) {
            size_t nl = s.find(L'\n');
            if (nl == std::wstring::npos) { s.clear(); break; }
            s = PathUtils::Trim(s.substr(nl + 1));
        }
        if (s.empty()) continue;

        size_t p = 0;
        std::wstring colName;
        if (s[0] == L'"' || s[0] == L'`' || s[0] == L'[') {
            wchar_t endQ = (s[0] == L'[') ? L']' : s[0];
            size_t qEnd = s.find(endQ, 1);
            if (qEnd == std::wstring::npos) continue;
            colName = s.substr(1, qEnd - 1);
            p = qEnd + 1;
        } else {
            size_t st = 0;
            while (p < s.size() && s[p] > L' ' && s[p] != L'(' && s[p] != L')') ++p;
            colName = s.substr(st, p - st);
            std::wstring kw = PathUtils::ToUpper(colName);
            if (kw == L"CONSTRAINT" || kw == L"PRIMARY" || kw == L"FOREIGN" ||
                kw == L"UNIQUE" || kw == L"CHECK") {
                const std::wstring itemUpper = PathUtils::ToUpper(s);
                const size_t pk = itemUpper.find(L"PRIMARY");
                if (pk != std::wstring::npos && itemUpper.find(L"KEY", pk) != std::wstring::npos) readKeyList(s.substr(pk));
                continue;
            }
        }
        if (colName.empty()) continue;

        int colIdx = static_cast<int>(outColNames.size());
        outColNames.push_back(colName);

        // Check for "INTEGER ... PRIMARY KEY" (excluding "PRIMARY KEY DESC")
        std::wstring restUpper = PathUtils::ToUpper(s.substr(p));
        size_t wp = 0;
        std::wstring typeTok = nextWordUpper(restUpper, wp);
        if (typeTok == L"INTEGER" && restUpper.find(L"PRIMARY") != std::wstring::npos &&
            restUpper.find(L"KEY") != std::wstring::npos &&
            restUpper.find(L"PRIMARY KEY DESC") == std::wstring::npos)
        {
            outRowidAliasCol = colIdx;
        }
        const size_t pkPos = restUpper.find(L"PRIMARY");
        if (pkPos != std::wstring::npos && restUpper.find(L"KEY", pkPos) != std::wstring::npos && pkNames.empty()) {
            pkNames.push_back(colName);
        }
    }

    if (outPkCols) {
        for (const auto& nm : pkNames) {
            const std::wstring want = PathUtils::ToLower(nm);
            for (size_t c = 0; c < outColNames.size(); ++c) {
                if (PathUtils::ToLower(outColNames[c]) != want) continue;
                if (std::find(outPkCols->begin(), outPkCols->end(), static_cast<int>(c)) == outPkCols->end())
                    outPkCols->push_back(static_cast<int>(c));
                break;
            }
        }
    }
}

} // namespace SqliteDetail

static bool ParseSqliteDatabase(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out, bool isGeoPackage = false) {
    if (raw.size() < 100 || std::memcmp(raw.data(), "SQLite format 3\0", 16) != 0) {
        return false;
    }

    uint32_t pageSize = SqliteDetail::RdBE16(raw.data() + 16);
    if (pageSize == 1) pageSize = 65536;
    if (pageSize < 512 || pageSize > 65536 || (pageSize & (pageSize - 1)) != 0) {
        return false;
    }
    uint8_t reservedSpace = raw[20];
    uint32_t usableSize = (pageSize > reservedSpace) ? (pageSize - reservedSpace) : pageSize;
    if (usableSize < 480) return false;

    // Page 1 holds the sqlite_master table b-tree: a leaf (0x0D) or interior (0x05) table page
    if (raw.size() > 100) {
        uint8_t p1Flag = raw[100];
        if (p1Flag != 0x0D && p1Flag != 0x05) {
            return false;
        }
    }

    uint32_t pageCount = SqliteDetail::RdBE32(raw.data() + 28);
    if (pageCount == 0 && pageSize > 0) {
        pageCount = static_cast<uint32_t>((raw.size() + pageSize - 1) / pageSize);
    }
    uint32_t schemaCookie = SqliteDetail::RdBE32(raw.data() + 40);
    uint32_t textEnc = SqliteDetail::RdBE32(raw.data() + 56);
    if (textEnc < 1 || textEnc > 3) textEnc = 1;
    uint32_t sqliteVer = SqliteDetail::RdBE32(raw.data() + 96);

    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = isGeoPackage ? L"OGC GeoPackage Spatial Database (.gpkg)"
                                   : L"SQLite 3 Database (.sqlite / .db)";

    SpreadsheetSheet schemaSheet;
    schemaSheet.name = L"SQLite_Schema";
    schemaSheet.maxCols = 4;
    schemaSheet.rows.push_back({ L"Object / Metric", L"Type", L"SQL DDL / Value", L"Root Page" });
    schemaSheet.rows.push_back({ L"Page Size (Bytes)", L"Header", std::to_wstring(pageSize), L"-" });
    schemaSheet.rows.push_back({ L"Total Pages", L"Header", std::to_wstring(pageCount), L"-" });
    schemaSheet.rows.push_back({ L"Text Encoding", L"Header",
        textEnc == 2 ? L"UTF-16LE" : (textEnc == 3 ? L"UTF-16BE" : L"UTF-8"), L"-" });
    schemaSheet.rows.push_back({ L"Schema Cookie", L"Header", std::to_wstring(schemaCookie), L"-" });
    if (sqliteVer > 0) {
        wchar_t vBuf[64] = {};
        swprintf_s(vBuf, L"%u.%u.%u", sqliteVer / 1000000, (sqliteVer / 1000) % 1000, sqliteVer % 1000);
        schemaSheet.rows.push_back({ L"SQLite Version", L"Header", vBuf, L"-" });
    }
    // Pages past the bytes handed in are read from the file; without the file (a database inside another
    // container) the rows stored past them cannot be listed, which the schema sheet then says
    SourceBytes source(raw, out);
    SqliteDetail::SqlitePager pager(source, pageSize);
    const bool pageCountCurrent = SqliteDetail::RdBE32(raw.data() + 28) != 0 &&
                                  SqliteDetail::RdBE32(raw.data() + 92) == SqliteDetail::RdBE32(raw.data() + 24);
    const uint64_t declaredBytes = static_cast<uint64_t>(pageCount) * pageSize;
    if (pageCountCurrent && declaredBytes > raw.size() && !source.HasMoreThanHead()) {
        schemaSheet.rows.push_back({ L"Bytes Read", L"Info",
            std::to_wstring(raw.size()) + L" of " + std::to_wstring(declaredBytes) +
            L" (rows stored beyond that point are not listed)", L"-" });
    }

    // 1. Decode sqlite_master (root B-Tree on Page 1): columns (type, name, tbl_name, rootpage, sql)
    struct MasterTableEntry {
        std::wstring name;
        uint32_t rootPage = 0;
        std::wstring sql;
        bool isSystem = false;
    };
    std::vector<MasterTableEntry> userTables;
    std::vector<SqliteDetail::SqliteDecodedRow> masterRows;
    {
        std::set<uint32_t> visited;
        SqliteDetail::WalkTableBTree(pager, 1, pageSize, usableSize, textEnc, 1024, visited, masterRows);
    }

    bool autoGeoPackage = isGeoPackage;
    for (const auto& mr : masterRows) {
        if (mr.cols.size() < 5) continue;
        std::wstring mType = mr.cols[0].text;
        std::wstring mName = mr.cols[1].text;
        uint32_t rootPg = (mr.cols[3].serialType >= 1 && mr.cols[3].serialType <= 9 && mr.cols[3].intVal > 0)
            ? static_cast<uint32_t>(mr.cols[3].intVal) : 0;
        std::wstring mSql = (mr.cols[4].serialType == 0) ? L"" : mr.cols[4].text;
        for (wchar_t& ch : mSql) {
            if (ch == L'\r' || ch == L'\n' || ch == L'\t') ch = L' ';
        }

        if (PathUtils::ToLower(mName) == L"gpkg_contents") {
            autoGeoPackage = true;
        }

        schemaSheet.rows.push_back({
            mName,
            PathUtils::ToUpper(mType),
            mSql.empty() ? L"(autoindex)" : mSql,
            rootPg > 0 ? std::to_wstring(rootPg) : L"-"
        });

        if (PathUtils::ToLower(mType) == L"table" && rootPg >= 2) {
            MasterTableEntry te;
            te.name = mName;
            te.rootPage = rootPg;
            te.sql = mSql;
            te.isSystem = (PathUtils::ToLower(mName).rfind(L"sqlite_", 0) == 0);
            userTables.push_back(std::move(te));
        }
    }

    // An empty sqlite_master is a database without tables. Its file may still hold the text of dropped tables'
    // CREATE statements in freed pages, which is why the schema is never taken from a scan of the raw bytes.
    if (masterRows.empty()) {
        schemaSheet.rows.push_back({ L"(schema)", L"Info", L"no tables, views, indexes or triggers", L"-" });
    }

    out.sheets.push_back(std::move(schemaSheet));

    // Order user tables ahead of sqlite_* internal tables
    std::stable_sort(userTables.begin(), userTables.end(), [](const MasterTableEntry& a, const MasterTableEntry& b) {
        return static_cast<int>(a.isSystem) < static_cast<int>(b.isSystem);
    });

    // 2. Decode up to 24 user B-Tree tables (up to 500 rows per table)
    constexpr size_t kMaxTables = 24;
    constexpr size_t kMaxRowsPerTable = 500;
    std::vector<std::array<double, 4>> gpkgContentBounds;

    for (size_t ti = 0; ti < userTables.size() && ti < kMaxTables; ++ti) {
        const auto& tbl = userTables[ti];
        std::vector<std::wstring> colNames;
        int rowidAliasCol = -1;
        bool withoutRowid = false;
        std::vector<int> pkCols;
        SqliteDetail::ParseCreateTableColumns(tbl.sql, colNames, rowidAliasCol, &withoutRowid, &pkCols);

        std::vector<SqliteDetail::SqliteDecodedRow> tRows;
        std::set<uint32_t> visited;
        if (withoutRowid) {
            rowidAliasCol = -1; // no rowid to stand in for an INTEGER PRIMARY KEY
            SqliteDetail::WalkIndexBTree(pager, tbl.rootPage, pageSize, usableSize, textEnc, kMaxRowsPerTable, visited, tRows);
            // the records hold the primary key columns first, then the others in table order
            if (!pkCols.empty()) {
                std::vector<int> recToTable(pkCols.begin(), pkCols.end());
                for (int c = 0; c < static_cast<int>(colNames.size()); ++c)
                    if (std::find(pkCols.begin(), pkCols.end(), c) == pkCols.end()) recToTable.push_back(c);
                for (auto& r : tRows) {
                    std::vector<SqliteDetail::SqliteDecodedCell> ordered(std::max(r.cols.size(), colNames.size()));
                    for (size_t k = 0; k < r.cols.size(); ++k) {
                        const size_t dst = (k < recToTable.size()) ? static_cast<size_t>(recToTable[k]) : k;
                        ordered[dst] = std::move(r.cols[k]);
                    }
                    r.cols = std::move(ordered);
                }
            }
        } else {
            SqliteDetail::WalkTableBTree(pager, tbl.rootPage, pageSize, usableSize, textEnc, kMaxRowsPerTable, visited, tRows);
        }

        size_t maxRowCols = colNames.size();
        for (const auto& r : tRows) {
            if (r.cols.size() > maxRowCols) maxRowCols = r.cols.size();
        }
        if (maxRowCols == 0) maxRowCols = 1;
        while (colNames.size() < maxRowCols) {
            colNames.push_back(L"col_" + std::to_wstring(colNames.size() + 1));
        }

        // Detect gpkg_contents bounding box columns if GeoPackage
        bool isGpkgContents = autoGeoPackage && (PathUtils::ToLower(tbl.name) == L"gpkg_contents");
        int minXCol = -1, minYCol = -1, maxXCol = -1, maxYCol = -1;
        if (isGpkgContents) {
            for (size_t c = 0; c < colNames.size(); ++c) {
                std::wstring cl = PathUtils::ToLower(colNames[c]);
                if (cl == L"min_x") minXCol = static_cast<int>(c);
                else if (cl == L"min_y") minYCol = static_cast<int>(c);
                else if (cl == L"max_x") maxXCol = static_cast<int>(c);
                else if (cl == L"max_y") maxYCol = static_cast<int>(c);
            }
        }

        SpreadsheetSheet tblSheet;
        tblSheet.name = tbl.name;
        tblSheet.maxCols = maxRowCols;
        tblSheet.rows.push_back(colNames);

        for (const auto& dr : tRows) {
            std::vector<std::wstring> rowCells(maxRowCols);
            std::wstring rowLabel = tbl.name + L" #" + std::to_wstring(dr.rowid);
            for (size_t c = 0; c < maxRowCols; ++c) {
                if (c < dr.cols.size()) {
                    const auto& cell = dr.cols[c];
                    if (static_cast<int>(c) == rowidAliasCol && cell.serialType == 0) {
                        rowCells[c] = std::to_wstring(dr.rowid);
                    } else if (cell.blobPtr && cell.blobLen >= 8 && cell.blobPtr[0] == 'G' && cell.blobPtr[1] == 'P') {
                        std::wstring wkt;
                        if (SqliteDetail::DecodeGeoPackageBlob(cell.blobPtr, cell.blobLen, wkt, out.geoPoints, rowLabel)) {
                            rowCells[c] = std::move(wkt);
                        } else {
                            rowCells[c] = cell.text;
                        }
                    } else {
                        rowCells[c] = cell.text;
                    }
                }
            }
            if (isGpkgContents && minXCol >= 0 && minYCol >= 0 && maxXCol >= 0 && maxYCol >= 0) {
                wchar_t *e1 = nullptr, *e2 = nullptr, *e3 = nullptr, *e4 = nullptr;
                double x1 = std::wcstod(rowCells[minXCol].c_str(), &e1);
                double y1 = std::wcstod(rowCells[minYCol].c_str(), &e2);
                double x2 = std::wcstod(rowCells[maxXCol].c_str(), &e3);
                double y2 = std::wcstod(rowCells[maxYCol].c_str(), &e4);
                if (e1 != rowCells[minXCol].c_str() && e2 != rowCells[minYCol].c_str() &&
                    e3 != rowCells[maxXCol].c_str() && e4 != rowCells[maxYCol].c_str() &&
                    std::fabs(y1) <= 90.0 && std::fabs(y2) <= 90.0 &&
                    std::fabs(x1) <= 180.0 && std::fabs(x2) <= 180.0)
                {
                    gpkgContentBounds.push_back({ x1, y1, x2, y2 });
                }
            }
            tblSheet.rows.push_back(std::move(rowCells));
        }

        out.sheets.push_back(std::move(tblSheet));
    }

    // If GeoPackage had bounding boxes in gpkg_contents but no WKB vector points, add bounding box corners
    if (autoGeoPackage && out.geoPoints.empty() && !gpkgContentBounds.empty()) {
        const auto& b = gpkgContentBounds[0];
        auto addCorner = [&](double lat, double lon, const wchar_t* lbl) {
            GpsTrackPoint pt;
            pt.lat = lat;
            pt.lon = lon;
            pt.label = lbl;
            out.geoPoints.push_back(std::move(pt));
        };
        addCorner(b[1], b[0], L"SW Bound");
        addCorner(b[3], b[0], L"NW Bound");
        addCorner(b[3], b[2], L"NE Bound");
        addCorner(b[1], b[2], L"SE Bound");
        addCorner(b[1], b[0], L"SW Close");
    }

    if (source.ReadPastHead() && !source.ReadFailed()) out.sourceReadFully = true;
    out.valid = true;
    return true;
}
