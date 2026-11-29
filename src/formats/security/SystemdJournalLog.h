#pragma once
// SystemdJournalLog.h — Linux systemd Binary Journal (.journal — "LPKSHHRH") Inspector

namespace Formats {

namespace DetailSystemdJournal {

inline std::wstring FormatId128Hex(const uint8_t* p16) {
    wchar_t buf[40]{};
    for (int i = 0; i < 16; ++i) {
        swprintf_s(buf + i * 2, 3, L"%02x", p16[i]);
    }
    return buf;
}

inline bool ReadJournalDataPayload(const std::vector<uint8_t>& raw, uint64_t objOff, std::string& outStr) {
    outStr.clear();
    if (objOff == 0ULL || objOff > raw.size() - 64u) return false;
    const size_t o = static_cast<size_t>(objOff);
    const uint8_t objType  = raw[o + 0u];
    const uint8_t objFlags = raw[o + 1u];
    const uint64_t objSize = ByteIO::RdU64LE(raw.data() + o + 8u);
    // OBJECT_DATA == 1; standard payload starts at +64 (compact mode may add +8 tail if >= 72, check printable key=)
    if (objType != 1u || objSize < 64u || objSize > raw.size() - o) return false;

    size_t payOff = 64u;
    if (objSize > 72u && objFlags == 0u) {
        // Detect HEADER_INCOMPATIBLE_COMPACT extra 8-byte entry_array fields (payload at +72 vs +64)
        auto hasKeyEq = [&](size_t start) {
            const size_t lim = std::min<size_t>(static_cast<size_t>(objSize), start + 48u);
            for (size_t k = start; k < lim; ++k) {
                const uint8_t c = raw[o + k];
                if (c == '=') return k > start;
                if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return false;
            }
            return false;
        };
        if (!hasKeyEq(64u) && hasKeyEq(72u)) payOff = 72u;
    }

    const uint8_t* src = raw.data() + o + payOff;
    const size_t srcLen = static_cast<size_t>(objSize) - payOff;
    if (objFlags == 0u) {
        outStr.assign(reinterpret_cast<const char*>(src), std::min<size_t>(srcLen, 2048u));
        return true;
    }
    std::vector<uint8_t> dec;
    if ((objFlags & 1u) != 0u && StreamCodecs::DecompressXzStream(src, srcLen, dec, 65536u)) {
        outStr.assign(reinterpret_cast<const char*>(dec.data()), std::min<size_t>(dec.size(), 2048u));
        return true;
    }
    if ((objFlags & 4u) != 0u && StreamCodecs::DecompressZstdFrame(src, srcLen, dec, 65536u)) {
        outStr.assign(reinterpret_cast<const char*>(dec.data()), std::min<size_t>(dec.size(), 2048u));
        return true;
    }
    return false;
}

} // namespace DetailSystemdJournal

inline bool ParseSystemdJournalLog(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    if (raw.size() < 208u || std::memcmp(raw.data(), "LPKSHHRH", 8) != 0) return false;

    const uint32_t incompFlags = ByteIO::RdU32LE(raw.data() + 12u);
    const uint8_t  state       = raw[16u];
    const uint64_t headerSize  = ByteIO::RdU64LE(raw.data() + 88u);
    const uint64_t arenaSize   = ByteIO::RdU64LE(raw.data() + 96u);
    const uint64_t nObjects    = ByteIO::RdU64LE(raw.data() + 144u);
    const uint64_t nEntries    = ByteIO::RdU64LE(raw.data() + 152u);

    if (headerSize < 208ULL || headerSize > raw.size() || (headerSize & 7ULL) != 0ULL) return false;
    const uint64_t arenaEnd = std::min<uint64_t>(raw.size(), headerSize + arenaSize);
    const bool isCompact = (incompFlags & 16u) != 0u; // HEADER_INCOMPATIBLE_COMPACT (1 << 4)

    SpreadsheetSheet entSh;
    entSh.name = L"Journal_Entries";
    entSh.rows.push_back({ L"Seq #", L"Timestamp (UTC)", L"Comm / Unit", L"PID", L"Priority", L"Message" });

    size_t pos = static_cast<size_t>(headerSize);
    while (arenaEnd - pos >= 16u && entSh.rows.size() < 4000u) {
        const uint8_t  objType = raw[pos + 0u];
        const uint64_t objSize = ByteIO::RdU64LE(raw.data() + pos + 8u);
        if (objSize < 16u || objSize > arenaEnd - pos) break;

        if (objType == 3u && objSize >= 64u) { // OBJECT_ENTRY = 3
            const uint64_t seqnum   = ByteIO::RdU64LE(raw.data() + pos + 16u);
            const uint64_t realUs   = ByteIO::RdU64LE(raw.data() + pos + 24u);
            const size_t itemStride = isCompact ? 4u : 16u;
            const size_t itemsBytes = static_cast<size_t>(objSize) - 64u;
            const size_t nItems     = std::min<size_t>(itemsBytes / itemStride, 128u);

            std::string msg, comm, pid, prio;
            for (size_t i = 0; i < nItems; ++i) {
                const uint8_t* ip = raw.data() + pos + 64u + i * itemStride;
                const uint64_t dOff = isCompact ? ByteIO::RdU32LE(ip) : ByteIO::RdU64LE(ip);
                std::string kv;
                if (!DetailSystemdJournal::ReadJournalDataPayload(raw, dOff, kv)) continue;
                if (kv.rfind("MESSAGE=", 0) == 0)            msg  = kv.substr(8);
                else if (kv.rfind("_COMM=", 0) == 0)         comm = kv.substr(6);
                else if (kv.rfind("SYSLOG_IDENTIFIER=", 0) == 0 && comm.empty()) comm = kv.substr(18);
                else if (kv.rfind("_PID=", 0) == 0)          pid  = kv.substr(5);
                else if (kv.rfind("PRIORITY=", 0) == 0)      prio = kv.substr(9);
            }

            entSh.rows.push_back({
                std::to_wstring(seqnum),
                ReaderText::FormatUnixUtc(static_cast<int64_t>(realUs / 1000000ULL)),
                PathUtils::Utf8ToWide(comm),
                PathUtils::Utf8ToWide(pid),
                PathUtils::Utf8ToWide(prio),
                PathUtils::Utf8ToWide(msg)
            });
        }

        const uint64_t aligned = (objSize + 7ULL) & ~7ULL;
        if (aligned > arenaEnd - pos) break;
        pos += static_cast<size_t>(aligned);
    }

    SpreadsheetSheet sumSh;
    sumSh.name = L"Journal_Header";
    sumSh.rows.push_back({ L"Property", L"Value" });
    sumSh.rows.push_back({ L"Journal State", (state == 0u) ? L"OFFLINE" : (state == 1u ? L"ONLINE" : (state == 2u ? L"ARCHIVED" : L"UNKNOWN")) });
    sumSh.rows.push_back({ L"Machine ID", DetailSystemdJournal::FormatId128Hex(raw.data() + 40u) });
    sumSh.rows.push_back({ L"Boot ID",    DetailSystemdJournal::FormatId128Hex(raw.data() + 56u) });
    sumSh.rows.push_back({ L"Total Objects / Entries", std::to_wstring(nObjects) + L" / " + std::to_wstring(nEntries) });
    sumSh.rows.push_back({ L"Layout Mode", isCompact ? L"Compact (systemd v252+)" : L"Standard 64-bit" });

    if (entSh.rows.size() <= 1u && nObjects == 0ULL) return false;

    FinalizeSheetCols(sumSh);
    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = L"systemd Binary Journal (.journal)";
    if (entSh.rows.size() > 1u) {
        FinalizeSheetCols(entSh);
        out.sheets.push_back(std::move(entSh));
    }
    out.sheets.push_back(std::move(sumSh));
    out.valid = true;
    return true;
}

} // namespace Formats
