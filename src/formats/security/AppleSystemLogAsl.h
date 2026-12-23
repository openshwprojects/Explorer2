#pragma once
// AppleSystemLogAsl.h — Apple System Log Binary Database (.asl — "ASL DB\0\0\0\0\0\0") Forensic Inspector

namespace Formats {

namespace DetailAppleAsl {

inline std::wstring ResolveAslStringRef(const std::vector<uint8_t>& raw, uint64_t ref) {
    if (ref == 0ULL) return {};
    // Top bit set: a string of up to 7 bytes stored in the reference itself (first byte 0x80 | length, then the
    // characters); asl_file.c reads the length from the low 4 bits
    if ((ref & (1ULL << 63)) != 0ULL) {
        const size_t len = static_cast<size_t>((ref >> 56) & 0x0FULL);
        if (len == 0u || len > 7u) return {};
        char buf[8]{};
        for (size_t i = 0; i < len; ++i) {
            const uint8_t c = static_cast<uint8_t>((ref >> (8u * (6u - i))) & 0xFFULL);
            buf[i] = (c >= 0x20u && c <= 0x7Eu) ? static_cast<char>(c) : '?';
        }
        return PathUtils::Utf8ToWide(std::string_view(buf, len));
    }
    // Otherwise `ref` is the file offset of a string record: [type=0x0001:u16be][len incl. NUL:u32be][bytes...]
    if (ref < 80ULL || ref > raw.size() - 6u) return {};
    const size_t off = static_cast<size_t>(ref);
    const uint16_t recType = ByteIO::RdU16BE(raw.data() + off);
    const uint32_t strLen  = ByteIO::RdU32BE(raw.data() + off + 2u);
    if (recType != 1u || strLen == 0u || strLen > raw.size() - off - 6u) return {};
    const size_t take = std::min<size_t>(strLen, 1024u);
    size_t actual = 0u;
    while (actual < take && raw[off + 6u + actual] != 0u) ++actual;
    return PathUtils::Utf8ToWide(std::string_view(reinterpret_cast<const char*>(raw.data() + off + 6u), actual));
}

inline const wchar_t* AslLevelName(uint16_t lvl) noexcept {
    switch (lvl) {
    case 0: return L"EMERG";
    case 1: return L"ALERT";
    case 2: return L"CRIT";
    case 3: return L"ERR";
    case 4: return L"WARNING";
    case 5: return L"NOTICE";
    case 6: return L"INFO";
    case 7: return L"DEBUG";
    default: return L"LEVEL";
    }
}

} // namespace DetailAppleAsl

inline bool ParseAppleSystemLogAsl(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    static constexpr char kAslMagic[12] = { 'A','S','L',' ','D','B', 0,0,0,0,0,0 };
    if (raw.size() < 80u || std::memcmp(raw.data(), kAslMagic, 12) != 0) return false;

    const uint32_t version  = ByteIO::RdU32BE(raw.data() + 12u);
    const uint64_t firstOff = ByteIO::RdU64BE(raw.data() + 16u);
    const uint64_t createTs = ByteIO::RdU64BE(raw.data() + 24u);
    if (version == 0u || version > 10u) return false;

    SpreadsheetSheet logSh;
    logSh.name = L"ASL_Events";
    logSh.rows.push_back({ L"Msg ID", L"Timestamp (UTC)", L"Level", L"Host", L"Sender [PID]", L"Facility", L"Message", L"UID", L"Other Keys" });

    // A message record as asl_file.c writes it (big-endian): type u16 (0), length u32 (of what follows it),
    // next u64, message id u64, time u64, nanoseconds u32, level u16, flags u16, pid / uid / gid / ruid / rgid /
    // refpid u32, key-value string count u32, then string references: host @66, sender @74, facility @82,
    // message @90, refproc @98, session @106, the key / value references @114, the previous record's offset last
    constexpr size_t kFixedRecord = 122u;
    uint64_t curOff = firstOff;
    size_t guardSteps = 0u;
    while (raw.size() >= kFixedRecord && curOff >= 80ULL && curOff <= raw.size() - kFixedRecord && guardSteps < 100000u) {
        ++guardSteps;
        const size_t o = static_cast<size_t>(curOff);
        const uint16_t recType = ByteIO::RdU16BE(raw.data() + o + 0u);
        const uint32_t recLen  = ByteIO::RdU32BE(raw.data() + o + 2u);
        if (recType != 0u || recLen < kFixedRecord - 6u || recLen > raw.size() - o - 6u) break;

        const uint64_t nextOff = ByteIO::RdU64BE(raw.data() + o + 6u);
        const uint64_t msgId   = ByteIO::RdU64BE(raw.data() + o + 14u);
        const uint64_t tsSec   = ByteIO::RdU64BE(raw.data() + o + 22u);
        const uint16_t level   = ByteIO::RdU16BE(raw.data() + o + 34u);
        const uint32_t pid     = ByteIO::RdU32BE(raw.data() + o + 38u);
        const uint32_t uid     = ByteIO::RdU32BE(raw.data() + o + 42u);
        const uint32_t kvCount = ByteIO::RdU32BE(raw.data() + o + 62u);
        const uint64_t hostRef = ByteIO::RdU64BE(raw.data() + o + 66u);
        const uint64_t sndRef  = ByteIO::RdU64BE(raw.data() + o + 74u);
        const uint64_t facRef  = ByteIO::RdU64BE(raw.data() + o + 82u);
        const uint64_t msgRef  = ByteIO::RdU64BE(raw.data() + o + 90u);

        // Key / value pairs (kvCount counts strings: key, value, key, value...) as far as the record holds them
        std::wstring others;
        const size_t recEnd = o + 6u + recLen;
        const size_t kvFit = (recEnd - (o + 114u) >= 8u) ? (recEnd - (o + 114u) - 8u) / 8u : 0u;
        const size_t kvStrings = std::min<size_t>(std::min<size_t>(kvCount, kvFit), 64u) & ~size_t(1);
        for (size_t k = 0; k < kvStrings; k += 2) {
            const std::wstring key = DetailAppleAsl::ResolveAslStringRef(raw, ByteIO::RdU64BE(raw.data() + o + 114u + k * 8u));
            const std::wstring val = DetailAppleAsl::ResolveAslStringRef(raw, ByteIO::RdU64BE(raw.data() + o + 122u + k * 8u));
            if (key.empty()) continue;
            if (!others.empty()) others += L"; ";
            others += key + L"=" + val;
        }

        std::wstring sender = DetailAppleAsl::ResolveAslStringRef(raw, sndRef);
        sender += L" [" + std::to_wstring(pid) + L"]";
        logSh.rows.push_back({
            std::to_wstring(msgId),
            ReaderText::FormatUnixUtc(static_cast<int64_t>(tsSec)),
            DetailAppleAsl::AslLevelName(level),
            DetailAppleAsl::ResolveAslStringRef(raw, hostRef),
            std::move(sender),
            DetailAppleAsl::ResolveAslStringRef(raw, facRef),
            DetailAppleAsl::ResolveAslStringRef(raw, msgRef),
            std::to_wstring(uid),
            std::move(others)
        });

        if (nextOff <= curOff) break; // strictly monotonic forward chain guard
        curOff = nextOff;
    }

    if (logSh.rows.size() <= 1u) return false;

    SpreadsheetSheet hdrSh;
    hdrSh.name = L"ASL_Header";
    hdrSh.rows.push_back({ L"Property", L"Value" });
    hdrSh.rows.push_back({ L"ASL DB Version", std::to_wstring(version) });
    hdrSh.rows.push_back({ L"Database Created", ReaderText::FormatUnixUtc(static_cast<int64_t>(createTs)) });
    hdrSh.rows.push_back({ L"Parsed Log Records", std::to_wstring(logSh.rows.size() - 1u) });

    FinalizeSheetCols(logSh);
    FinalizeSheetCols(hdrSh);
    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = L"Apple System Log Binary Database (.asl v" + std::to_wstring(version) + L")";
    out.sheets.push_back(std::move(logSh));
    out.sheets.push_back(std::move(hdrSh));
    out.valid = true;
    return true;
}

} // namespace Formats
