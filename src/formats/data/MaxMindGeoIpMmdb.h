#pragma once
// MaxMindGeoIpMmdb.h — MaxMind DB GeoIP2 / GeoLite2 Binary Database (.mmdb) Inspector

namespace Formats {

namespace DetailMaxMindMmdb {

struct MmdbVal {
    enum Kind { Null, Str, UInt, Int, Dbl, Bool, Map, Arr } kind = Null;
    std::string sVal;
    uint64_t uVal = 0ULL;
    int64_t iVal  = 0LL;
    double dVal   = 0.0;
    std::vector<std::pair<std::string, MmdbVal>> mapItems;
    std::vector<MmdbVal> arrItems;

    const MmdbVal* Find(std::string_view k) const {
        for (const auto& kv : mapItems) {
            if (kv.first == k) return &kv.second;
        }
        return nullptr;
    }
};

inline bool DecodeMmdbValue(
    const uint8_t* secBase,
    size_t secSize,
    size_t& pos,
    int depth,
    MmdbVal& out)
{
    out = {};
    if (depth > 16 || pos >= secSize) return false;
    const uint8_t ctrl = secBase[pos++];
    uint32_t type = (ctrl >> 5) & 7u;

    if (type == 1u) {
        // Pointer: ss = (ctrl >> 3) & 3, vvv = ctrl & 7
        const uint32_t pSize = (ctrl >> 3) & 3u;
        const uint32_t v3    = ctrl & 7u;
        uint64_t target64 = 0ULL;
        if (pSize == 0u) {
            if (pos >= secSize) return false;
            target64 = (static_cast<uint64_t>(v3) << 8) | secBase[pos++];
        } else if (pSize == 1u) {
            if (secSize - pos < 2u) return false;
            target64 = 2048ULL + ((static_cast<uint64_t>(v3) << 16) | ByteIO::RdU16BE(secBase + pos));
            pos += 2u;
        } else if (pSize == 2u) {
            if (secSize - pos < 3u) return false;
            target64 = 526336ULL + ((static_cast<uint64_t>(v3) << 24) |
                                    (static_cast<uint64_t>(secBase[pos]) << 16) |
                                    ByteIO::RdU16BE(secBase + pos + 1u));
            pos += 3u;
        } else {
            if (secSize - pos < 4u) return false;
            target64 = ByteIO::RdU32BE(secBase + pos);
            pos += 4u;
        }
        if (target64 >= secSize) return false;
        size_t ptrPos = static_cast<size_t>(target64);
        return DecodeMmdbValue(secBase, secSize, ptrPos, depth + 1, out);
    }

    if (type == 0u) {
        if (pos >= secSize) return false;
        type = 7u + secBase[pos++];
    }

    size_t payLen = ctrl & 0x1Fu;
    if (payLen == 29u) {
        if (pos >= secSize) return false;
        payLen = 29u + secBase[pos++];
    } else if (payLen == 30u) {
        if (secSize - pos < 2u) return false;
        payLen = 285u + ByteIO::RdU16BE(secBase + pos);
        pos += 2u;
    } else if (payLen == 31u) {
        if (secSize - pos < 3u) return false;
        payLen = 65821u + ((static_cast<size_t>(secBase[pos]) << 16) | ByteIO::RdU16BE(secBase + pos + 1u));
        pos += 3u;
    }

    switch (type) {
    case 2u: // UTF-8 String
        if (payLen > secSize - pos) return false;
        out.kind = MmdbVal::Str;
        out.sVal.assign(reinterpret_cast<const char*>(secBase + pos), std::min<size_t>(payLen, 1024u));
        pos += payLen;
        return true;
    case 3u: // IEEE-754 Double (8B)
        if (payLen != 8u || secSize - pos < 8u) return false;
        out.kind = MmdbVal::Dbl;
        out.dVal = ByteIO::RdFiniteF64(secBase + pos, true);
        pos += 8u;
        return true;
    case 4u: // Bytes
        if (payLen > secSize - pos) return false;
        out.kind = MmdbVal::Str;
        out.sVal = PathUtils::WideToUtf8(DetailStructuredDataDoc::HexBytes(secBase + pos, payLen, 16));
        pos += payLen;
        return true;
    case 5u: // uint16
    case 6u: // uint32
    case 9u: // uint64
    case 10u: { // uint128 (keep low 64)
        if (payLen > 16u || payLen > secSize - pos) return false;
        uint64_t v = 0ULL;
        for (size_t i = 0; i < payLen; ++i) v = (v << 8) | secBase[pos + i];
        pos += payLen;
        out.kind = MmdbVal::UInt;
        out.uVal = v;
        return true;
    }
    case 8u: { // int32
        if (payLen > 4u || payLen > secSize - pos) return false;
        uint32_t v = 0u;
        for (size_t i = 0; i < payLen; ++i) v = (v << 8) | secBase[pos + i];
        pos += payLen;
        out.kind = MmdbVal::Int;
        out.iVal = static_cast<int32_t>(v);
        return true;
    }
    case 7u: { // Map (payLen = key-value pair count)
        if (payLen > 4096u) return false;
        out.kind = MmdbVal::Map;
        out.mapItems.reserve(payLen);
        for (size_t i = 0; i < payLen; ++i) {
            MmdbVal k, v;
            if (!DecodeMmdbValue(secBase, secSize, pos, depth + 1, k) || k.kind != MmdbVal::Str) return false;
            if (!DecodeMmdbValue(secBase, secSize, pos, depth + 1, v)) return false;
            out.mapItems.emplace_back(std::move(k.sVal), std::move(v));
        }
        return true;
    }
    case 11u: { // Array (payLen = element count)
        if (payLen > 4096u) return false;
        out.kind = MmdbVal::Arr;
        out.arrItems.reserve(payLen);
        for (size_t i = 0; i < payLen; ++i) {
            MmdbVal elem;
            if (!DecodeMmdbValue(secBase, secSize, pos, depth + 1, elem)) return false;
            out.arrItems.push_back(std::move(elem));
        }
        return true;
    }
    case 14u: // Boolean (size == 0 or 1)
        out.kind = MmdbVal::Bool;
        out.uVal = (payLen != 0u) ? 1ULL : 0ULL;
        return true;
    case 15u: // Float (4B)
        if (payLen != 4u || secSize - pos < 4u) return false;
        out.kind = MmdbVal::Dbl;
        out.dVal = static_cast<double>(ByteIO::RdFiniteF32BE(secBase + pos));
        pos += 4u;
        return true;
    default:
        return false;
    }
}

} // namespace DetailMaxMindMmdb

inline bool ParseMaxMindGeoIpMmdb(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    static constexpr uint8_t kMetaMarker[14] = {
        0xABu, 0xCDu, 0xEFu, 'M','a','x','M','i','n','d','.','c','o','m'
    };
    if (raw.size() < 32u) return false;

    // Per MaxMind DB spec, metadata block is <= 128 KiB at the end of the file
    const size_t scanStart = (raw.size() > 131072u) ? (raw.size() - 131072u) : 0u;
    size_t metaOff = std::string_view::npos;
    for (size_t i = raw.size() - 14u; ; --i) {
        if (std::memcmp(raw.data() + i, kMetaMarker, 14) == 0) {
            metaOff = i + 14u;
            break;
        }
        if (i <= scanStart) break;
    }
    if (metaOff == std::string_view::npos || metaOff >= raw.size()) return false;

    DetailMaxMindMmdb::MmdbVal meta;
    size_t mPos = 0u;
    if (!DetailMaxMindMmdb::DecodeMmdbValue(raw.data() + metaOff, raw.size() - metaOff, mPos, 0, meta) ||
        meta.kind != DetailMaxMindMmdb::MmdbVal::Map)
    {
        return false;
    }

    const auto* dbType = meta.Find("database_type");
    const auto* nodeCnt = meta.Find("node_count");
    const auto* recSz   = meta.Find("record_size");
    const auto* ipVer   = meta.Find("ip_version");
    const auto* majVer  = meta.Find("binary_format_major_version");
    const auto* minVer  = meta.Find("binary_format_minor_version");
    const auto* epoch   = meta.Find("build_epoch");

    if (!dbType || !nodeCnt || !recSz || recSz->uVal == 0ULL || recSz->uVal > 64ULL ||
        nodeCnt->uVal > (1ULL << 36))
    {
        return false;
    }

    const uint64_t treeBytes = (nodeCnt->uVal * recSz->uVal * 2ULL) / 8ULL;
    if (treeBytes > metaOff - 14u) return false;

    SpreadsheetSheet sh;
    sh.name = L"MMDB_Metadata";
    sh.rows.push_back({ L"Property", L"Value" });
    sh.rows.push_back({ L"Database Type", PathUtils::Utf8ToWide(dbType->sVal) });
    sh.rows.push_back({ L"Format Version",
        std::to_wstring(majVer ? majVer->uVal : 2ULL) + L"." + std::to_wstring(minVer ? minVer->uVal : 0ULL) });
    sh.rows.push_back({ L"IP Version", L"IPv" + std::to_wstring(ipVer ? ipVer->uVal : 6ULL) });
    sh.rows.push_back({ L"Search Tree Nodes", std::to_wstring(nodeCnt->uVal) });
    sh.rows.push_back({ L"Record Size (bits)", std::to_wstring(recSz->uVal) });
    sh.rows.push_back({ L"Search Tree Footprint", PathUtils::FormatByteSize(treeBytes) });
    if (epoch) {
        sh.rows.push_back({ L"Build Timestamp", ReaderText::FormatUnixUtc(static_cast<int64_t>(epoch->uVal)) });
    }
    if (const auto* langs = meta.Find("languages"); langs && langs->kind == DetailMaxMindMmdb::MmdbVal::Arr) {
        std::wstring ls;
        for (size_t i = 0; i < langs->arrItems.size(); ++i) {
            if (i > 0u) ls += L", ";
            ls += PathUtils::Utf8ToWide(langs->arrItems[i].sVal);
        }
        sh.rows.push_back({ L"Languages", std::move(ls) });
    }
    if (const auto* desc = meta.Find("description"); desc && desc->kind == DetailMaxMindMmdb::MmdbVal::Map) {
        for (const auto& kv : desc->mapItems) {
            sh.rows.push_back({ L"Description [" + PathUtils::Utf8ToWide(kv.first) + L"]", PathUtils::Utf8ToWide(kv.second.sVal) });
        }
    }

    FinalizeSheetCols(sh);
    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = L"MaxMind GeoIP Database (.mmdb — " + PathUtils::Utf8ToWide(dbType->sVal) + L")";
    out.sheets.push_back(std::move(sh));
    out.valid = true;
    return true;
}

} // namespace Formats
