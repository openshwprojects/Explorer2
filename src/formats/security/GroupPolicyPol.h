#pragma once
// GroupPolicyPol.h — Windows Group Policy Registry.pol (.pol)

namespace Formats {

inline bool ParseGroupPolicyPolDoc(const std::vector<uint8_t>& raw, const std::wstring& ext, ParsedOfficeDocument& out) {
    if ((raw.size() >= 8 && std::memcmp(raw.data(), "PReg\x01\x00\x00\x00", 8) == 0) || ext == L".pol") {
        if (raw.size() < 8 || std::memcmp(raw.data(), "PReg", 4) != 0) return false;
        const uint32_t ver = DetailStructuredDataDoc::RdU32LE(raw.data() + 4);
        if (ver == 0u || ver > 2u) return false;

        SpreadsheetSheet sh;
        sh.name = L"GroupPolicy_Rules";
        sh.maxCols = 4;
        sh.rows.push_back({ L"Registry Key", L"Value Name", L"Reg Type", L"Policy Data" });

        size_t pos = 8u;
        while (raw.size() - pos >= 16u && sh.rows.size() < 2000) {
            if (DetailStructuredDataDoc::RdU16LE(raw.data() + pos) != 0x005Bu) { pos += 2u; continue; } // '['
            pos += 2u;
            std::wstring key = DetailStructuredDataDoc::ReadUtf16LE(raw.data() + pos, raw.size() - pos);
            const size_t keyBytes = (key.size() + 1u) * 2u;
            if (keyBytes > raw.size() - pos) break;
            pos += keyBytes;
            if (raw.size() - pos < 2u || DetailStructuredDataDoc::RdU16LE(raw.data() + pos) != 0x003Bu) break; // ';'
            pos += 2u;

            std::wstring val = DetailStructuredDataDoc::ReadUtf16LE(raw.data() + pos, raw.size() - pos);
            const size_t valBytes = (val.size() + 1u) * 2u;
            if (valBytes > raw.size() - pos) break;
            pos += valBytes;
            if (raw.size() - pos < 10u || DetailStructuredDataDoc::RdU16LE(raw.data() + pos) != 0x003Bu) break; // ';'
            pos += 2u;

            const uint32_t rType = DetailStructuredDataDoc::RdU32LE(raw.data() + pos); pos += 4u;
            if (raw.size() - pos < 6u || DetailStructuredDataDoc::RdU16LE(raw.data() + pos) != 0x003Bu) break; // ';'
            pos += 2u;
            const uint32_t rSize = DetailStructuredDataDoc::RdU32LE(raw.data() + pos); pos += 4u;
            if (raw.size() - pos < 2u || DetailStructuredDataDoc::RdU16LE(raw.data() + pos) != 0x003Bu) break; // ';'
            pos += 2u;
            if (rSize > raw.size() - pos) break;

            std::wstring tStr;
            switch (rType) {
            case 0:  tStr = L"REG_NONE"; break;
            case 1:  tStr = L"REG_SZ"; break;
            case 2:  tStr = L"REG_EXPAND_SZ"; break;
            case 3:  tStr = L"REG_BINARY"; break;
            case 4:  tStr = L"REG_DWORD"; break;
            case 5:  tStr = L"REG_DWORD_BIG_ENDIAN"; break;
            case 7:  tStr = L"REG_MULTI_SZ"; break;
            case 11: tStr = L"REG_QWORD"; break;
            default: tStr = L"REG_TYPE_" + std::to_wstring(rType); break;
            }

            std::wstring dStr;
            if (rType == 4 && rSize >= 4u) {
                dStr = std::to_wstring(DetailStructuredDataDoc::RdU32LE(raw.data() + pos));
            } else if (rType == 5 && rSize >= 4u) {
                dStr = std::to_wstring(ByteIO::RdU32BE(raw.data() + pos));
            } else if (rType == 11 && rSize >= 8u) {
                dStr = std::to_wstring(ByteIO::RdU64LE(raw.data() + pos));
            } else if (rType == 1 || rType == 2) {
                dStr = DetailStructuredDataDoc::ReadUtf16LE(raw.data() + pos, rSize);
            } else if (rType == 7) {
                // REG_MULTI_SZ: sequence of NUL-terminated UTF-16LE strings ended by empty string
                size_t mp = 0u;
                while (mp + 2u <= rSize) {
                    std::wstring item = DetailStructuredDataDoc::ReadUtf16LE(raw.data() + pos + mp, rSize - mp);
                    mp += (item.size() + 1u) * 2u;
                    if (item.empty()) break;
                    if (!dStr.empty()) dStr += L" | ";
                    dStr += item;
                }
            } else if (rSize == 0u) {
                dStr = L"(empty)";
            } else {
                dStr = DetailStructuredDataDoc::HexBytes(raw.data() + pos, rSize, 16);
            }

            pos += rSize;
            if (raw.size() - pos < 2u || DetailStructuredDataDoc::RdU16LE(raw.data() + pos) != 0x005Du) break; // ']'
            pos += 2u;
            sh.rows.push_back({ std::move(key), std::move(val), std::move(tStr), std::move(dStr) });
        }

        // Valid empty Registry.pol is exactly 8 bytes ("PReg\x01\x00\x00\x00"); any larger file with 0 valid '[...]' rules is corrupt!
        if (sh.rows.size() <= 1 && raw.size() != 8u) return false;
        if (sh.rows.size() <= 1) return false;

        out.kind = OfficeFileKind::SqliteDb;
        out.isSpreadsheet = true;
        out.formatTitle = L"Windows Group Policy Registry.pol (PReg v" + std::to_wstring(ver) + L")";
        out.sheets.push_back(std::move(sh));
        out.valid = true;
        return true;
    }

    return false;
}

} // namespace Formats
