#pragma once
// TrackerMod.h — ProTracker / Ultimate SoundTracker / Amiga Module (.mod) Inspector

namespace Formats {
namespace DetailMediaAndScoreDoc {

inline bool IsClassic15SampleSoundTrackerMod(const std::vector<uint8_t>& raw) {
    // Classic 15-sample Ultimate SoundTracker .mod:
    //   0..19    : 20-byte ASCII song title
    //   20..469  : 15 * 30-byte sample headers
    //   470      : songLength (1..128)
    //   471      : restartPos / CIA tempo (<= 220)
    //   472..599 : 128-byte pattern order table (each < 64)
    //   600..    : numPatterns * 1024-byte 4-channel pattern data
    if (raw.size() < 1624u) return false;

    for (size_t i = 0; i < 20u; ++i) {
        uint8_t c = raw[i];
        if (c != 0u && (c < 0x20u || c > 0x7Eu)) return false;
    }

    bool anySampleOrTitle = (raw[0] >= 0x21u && raw[0] <= 0x7Eu);
    for (int s = 0; s < 15; ++s) {
        const uint8_t* sp = raw.data() + 20u + static_cast<size_t>(s) * 30u;
        for (size_t k = 0; k < 22u; ++k) {
            uint8_t c = sp[k];
            if (c != 0u && (c < 0x20u || c > 0x7Eu)) return false;
        }
        if ((sp[24] & 0xF0u) != 0u) return false; // upper nibble of finetune must be 0
        if (sp[25] > 64u) return false;           // Amiga Paula volume is 0..64
        const uint32_t sLen = static_cast<uint32_t>(DetailBinarySysDoc::RdU16BE(sp + 22u)) * 2u;
        if (sLen > 0u || (sp[0] >= 0x21u && sp[0] <= 0x7Eu)) anySampleOrTitle = true;
    }
    if (!anySampleOrTitle) return false;

    const uint8_t songLen = raw[470u];
    if (songLen == 0u || songLen > 128u) return false;

    uint8_t maxPat = 0u;
    for (size_t i = 0; i < 128u; ++i) {
        const uint8_t p = raw[472u + i];
        if (p >= 64u) return false;
        if (p > maxPat) maxPat = p;
    }
    const uint64_t minSize = 600ULL + static_cast<uint64_t>(maxPat + 1u) * 1024ULL;
    return raw.size() >= minSize;
}

inline bool ParseTrackerMod(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    int channels = 0;
    int numSampleSlots = 31;
    size_t orderBase = 950u;
    std::string sig;

    if (raw.size() >= 1084u) {
        sig.assign(reinterpret_cast<const char*>(raw.data() + 1080u), 4u);
        if (sig == "M.K." || sig == "M!K!" || sig == "M&K!" || sig == "FLT4" ||
            sig == "EXO4" || sig == "FA04" || sig == "NSMS" || sig == "LARD") {
            channels = 4;
        } else if (sig == "FA06") {
            channels = 6;
        } else if (sig == "FLT8" || sig == "OCTA" || sig == "CD81" || sig == "OKTA" ||
                   sig == "EXO8" || sig == "FA08" || sig == "CD61") {
            channels = (sig == "CD61") ? 6 : 8;
        } else if (sig.size() == 4 && sig.substr(1, 3) == "CHN" && sig[0] >= '1' && sig[0] <= '9') {
            channels = sig[0] - '0';
        } else if (sig.size() == 4 && (sig.substr(2, 2) == "CH" || sig.substr(2, 2) == "CN") &&
                   sig[0] >= '0' && sig[0] <= '9' && sig[1] >= '0' && sig[1] <= '9') {
            channels = (sig[0] - '0') * 10 + (sig[1] - '0');
        } else if (sig.size() == 4 && sig.substr(0, 3) == "TDZ" && sig[3] >= '1' && sig[3] <= '3') {
            channels = sig[3] - '0';
        }
    }

    if (channels <= 0 || channels > 64) {
        if (!IsClassic15SampleSoundTrackerMod(raw)) return false;
        channels = 4;
        numSampleSlots = 15;
        orderBase = 470u;
        sig = "UST-15";
    }

    const uint8_t songLength = raw[orderBase];
    const uint8_t restartPos = raw[orderBase + 1u];
    if (songLength == 0u || songLength > 128u) return false;

    uint8_t maxPat = 0u;
    std::wstring orderPreview;
    for (int i = 0; i < 128; ++i) {
        const uint8_t ord = raw[orderBase + 2u + static_cast<size_t>(i)];
        if (ord >= 128u) return false;
        if (ord > maxPat) maxPat = ord;
        if (i < static_cast<int>(songLength) && i < 24) {
            if (!orderPreview.empty()) orderPreview += L", ";
            orderPreview += std::to_wstring(ord);
        }
    }
    const int numPatterns = static_cast<int>(maxPat) + 1;
    const std::wstring songTitle = FixedAsciiField(raw.data(), 20);

    SpreadsheetSheet smp;
    smp.name = L"Samples";
    smp.rows.push_back({ L"#", L"Sample Name", L"Length (Bytes)", L"Finetune", L"Volume", L"Loop Start", L"Loop Length" });
    uint64_t totalSampleBytes = 0ULL;
    for (int i = 0; i < numSampleSlots; ++i) {
        const uint8_t* sp = raw.data() + 20u + static_cast<size_t>(i) * 30u;
        std::wstring sName = FixedAsciiField(sp, 22);
        const uint32_t lenBytes = static_cast<uint32_t>(DetailBinarySysDoc::RdU16BE(sp + 22u)) * 2u;
        int ft = sp[24] & 0x0F;
        if (ft >= 8) ft -= 16;
        const uint8_t vol = sp[25];
        const uint32_t loopStart = static_cast<uint32_t>(DetailBinarySysDoc::RdU16BE(sp + 26u)) * 2u;
        const uint32_t loopLen   = static_cast<uint32_t>(DetailBinarySysDoc::RdU16BE(sp + 28u)) * 2u;
        totalSampleBytes += lenBytes;
        if (!sName.empty() || lenBytes > 0u) {
            smp.rows.push_back({
                std::to_wstring(i + 1), sName, std::to_wstring(lenBytes),
                std::to_wstring(ft), std::to_wstring(vol),
                std::to_wstring(loopStart), std::to_wstring(loopLen)
            });
        }
    }
    FinalizeSheetCols(smp);

    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = (numSampleSlots == 15) ? L"SoundTracker 15-Sample Module (.mod)"
                                             : L"ProTracker / Amiga Module (.mod)";

    SpreadsheetSheet hdr;
    hdr.name = L"MOD_Header";
    hdr.rows.push_back({ L"Property", L"Value" });
    hdr.rows.push_back({ L"Song Title", songTitle.empty() ? L"(Untitled)" : songTitle });
    hdr.rows.push_back({ L"Format Tag", PathUtils::Utf8ToWide(sig) });
    hdr.rows.push_back({ L"Channels", std::to_wstring(channels) });
    hdr.rows.push_back({ L"Sample Slots", std::to_wstring(numSampleSlots) });
    hdr.rows.push_back({ L"Song Length (Orders)", std::to_wstring(songLength) });
    hdr.rows.push_back({ L"Restart Position", std::to_wstring(restartPos) });
    hdr.rows.push_back({ L"Pattern Count", std::to_wstring(numPatterns) });
    hdr.rows.push_back({ L"Total Sample Data (Bytes)", std::to_wstring(totalSampleBytes) });
    hdr.rows.push_back({ L"Order Table", orderPreview });
    FinalizeSheetCols(hdr);

    out.sheets.push_back(std::move(hdr));
    out.sheets.push_back(std::move(smp));
    out.valid = true;
    return true;
}

} // namespace DetailMediaAndScoreDoc

inline bool ParseTrackerModDoc(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) { return DetailMediaAndScoreDoc::ParseTrackerMod(raw, out); }

} // namespace Formats
