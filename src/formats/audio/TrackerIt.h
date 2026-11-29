#pragma once
// TrackerIt.h — Impulse Tracker Module (.it) Inspector

namespace Formats {
namespace DetailMediaAndScoreDoc {

inline bool ParseTrackerIt(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    if (raw.size() < 192u || std::memcmp(raw.data(), "IMPM", 4) != 0) return false;

    const std::wstring songName = FixedAsciiField(raw.data() + 4u, 26);
    const uint16_t ordNum  = DetailBinarySysDoc::RdU16LE(raw.data() + 32u);
    const uint16_t insNum  = DetailBinarySysDoc::RdU16LE(raw.data() + 34u);
    const uint16_t smpNum  = DetailBinarySysDoc::RdU16LE(raw.data() + 36u);
    const uint16_t patNum  = DetailBinarySysDoc::RdU16LE(raw.data() + 38u);
    const uint16_t cwtv    = DetailBinarySysDoc::RdU16LE(raw.data() + 40u);
    const uint16_t cmwt    = DetailBinarySysDoc::RdU16LE(raw.data() + 42u);
    const uint16_t flags   = DetailBinarySysDoc::RdU16LE(raw.data() + 44u);
    const uint16_t special = DetailBinarySysDoc::RdU16LE(raw.data() + 46u);
    const uint8_t  initSpd = raw[50u];
    const uint8_t  initTmp = raw[51u];

    if (ordNum > 4096u || insNum > 4096u || smpNum > 4096u || patNum > 4096u) return false;
    const uint64_t ptrTablesEnd = 192ULL + ordNum + (static_cast<uint64_t>(insNum) + smpNum + patNum) * 4ULL;
    if (ptrTablesEnd > raw.size()) return false;

    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = L"Impulse Tracker Module (.it)";

    SpreadsheetSheet hdr;
    hdr.name = L"IT_Header";
    hdr.rows.push_back({ L"Property", L"Value" });
    hdr.rows.push_back({ L"Song Name", songName.empty() ? L"(Untitled)" : songName });
    hdr.rows.push_back({ L"Tracker CWTV / CMWT", DetailBinarySysDoc::Hex32(cwtv) + L" / " + DetailBinarySysDoc::Hex32(cmwt) });
    hdr.rows.push_back({ L"Output Mode", (flags & 1u) ? L"Stereo" : L"Mono" });
    hdr.rows.push_back({ L"Orders / Instruments / Samples / Patterns",
        std::to_wstring(ordNum) + L" / " + std::to_wstring(insNum) + L" / " + std::to_wstring(smpNum) + L" / " + std::to_wstring(patNum) });
    hdr.rows.push_back({ L"Initial Speed / Tempo", std::to_wstring(initSpd) + L" / " + std::to_wstring(initTmp) + L" BPM" });

    // Optional embedded song message (special bit 0): msgLen @ +54, msgOff @ +56 (CR-separated ASCII text)
    if ((special & 1u) != 0u) {
        const uint16_t msgLen = DetailBinarySysDoc::RdU16LE(raw.data() + 54u);
        const uint32_t msgOff = DetailBinarySysDoc::RdU32LE(raw.data() + 56u);
        if (msgLen > 0u && msgOff <= raw.size() && msgLen <= raw.size() - msgOff) {
            std::string msg;
            const size_t take = std::min<size_t>(msgLen, 512u);
            for (size_t k = 0; k < take; ++k) {
                const uint8_t c = raw[msgOff + k];
                if (c == 0u) break;
                if (c == '\r' || c == '\n') {
                    if (!msg.empty() && msg.back() != ' ') msg.push_back(' ');
                } else if (c >= 0x20u && c <= 0x7Eu) {
                    msg.push_back(static_cast<char>(c));
                }
            }
            if (!msg.empty()) {
                hdr.rows.push_back({ L"Song Message", PathUtils::Utf8ToWide(msg) });
            }
        }
    }
    FinalizeSheetCols(hdr);

    SpreadsheetSheet tbl;
    tbl.name = L"Instruments_&_Samples";
    tbl.rows.push_back({ L"Kind", L"#", L"Name", L"DOS Filename", L"Length", L"C5Speed (Hz)", L"Flags" });

    const bool oldInsFmt = (cmwt > 0u && cmwt < 0x0200u);
    const size_t minInsBytes = oldInsFmt ? 48u : 60u;
    const size_t insNameOff  = oldInsFmt ? 17u : 32u;

    const size_t insTab = 192u + static_cast<size_t>(ordNum);
    for (uint16_t i = 0; i < insNum && insTab + static_cast<size_t>(i + 1u) * 4u <= raw.size(); ++i) {
        const uint32_t off = DetailBinarySysDoc::RdU32LE(raw.data() + insTab + static_cast<size_t>(i) * 4u);
        // 32-bit overflow-safe bounds check!
        if (off <= raw.size() && minInsBytes <= raw.size() - off && std::memcmp(raw.data() + off, "IMPI", 4) == 0) {
            tbl.rows.push_back({
                L"Instrument", std::to_wstring(i + 1),
                FixedAsciiField(raw.data() + off + insNameOff, 26),
                FixedAsciiField(raw.data() + off + 4u, 12),
                L"-", L"-", oldInsFmt ? L"IT 1.xx" : L"IT 2.xx"
            });
        }
    }

    const size_t smpTab = insTab + static_cast<size_t>(insNum) * 4u;
    for (uint16_t s = 0; s < smpNum && smpTab + static_cast<size_t>(s + 1u) * 4u <= raw.size(); ++s) {
        const uint32_t off = DetailBinarySysDoc::RdU32LE(raw.data() + smpTab + static_cast<size_t>(s) * 4u);
        if (off <= raw.size() && 64u <= raw.size() - off && std::memcmp(raw.data() + off, "IMPS", 4) == 0) {
            const uint8_t sflg = raw[off + 18u];
            std::wstring flgDesc = (sflg & 0x02u) ? L"16-bit" : L"8-bit";
            if (sflg & 0x04u) flgDesc += L", Stereo";
            if (sflg & 0x08u) flgDesc += L", Compressed";
            if (sflg & 0x10u) flgDesc += (sflg & 0x40u) ? L", PingPong" : L", Loop";
            tbl.rows.push_back({
                L"Sample", std::to_wstring(s + 1),
                FixedAsciiField(raw.data() + off + 20u, 26),
                FixedAsciiField(raw.data() + off + 4u, 12),
                std::to_wstring(DetailBinarySysDoc::RdU32LE(raw.data() + off + 48u)),
                std::to_wstring(DetailBinarySysDoc::RdU32LE(raw.data() + off + 60u)),
                std::move(flgDesc)
            });
        }
    }
    FinalizeSheetCols(tbl);

    out.sheets.push_back(std::move(hdr));
    if (tbl.rows.size() > 1) out.sheets.push_back(std::move(tbl));
    out.valid = true;
    return true;
}

} // namespace DetailMediaAndScoreDoc

inline bool ParseTrackerItDoc(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) { return DetailMediaAndScoreDoc::ParseTrackerIt(raw, out); }

} // namespace Formats
