#pragma once
// AmrAudio.h — AMR speech recordings (.amr narrow-band, .awb wide-band; RFC 4867 storage format): the magic
// line, then one frame every 20 ms, each starting with a byte that names its mode. The frames are counted for
// the running time, and the modes used are listed with their bit rates.

namespace Formats {
namespace DetailAmr {

// Bytes of a frame, its first byte included, for frame types 0-15
inline uint32_t FrameBytes(bool wideBand, uint32_t frameType) {
    static const uint8_t kNarrow[16] = { 13, 14, 16, 18, 20, 21, 27, 32, 6, 1, 1, 1, 1, 1, 1, 1 };
    static const uint8_t kWide[16]   = { 18, 24, 33, 37, 41, 47, 51, 59, 61, 6, 1, 1, 1, 1, 1, 1 };
    return wideBand ? kWide[frameType & 15u] : kNarrow[frameType & 15u];
}

inline std::wstring ModeName(bool wideBand, uint32_t frameType) {
    static const wchar_t* const kNarrow[8] = { L"4.75", L"5.15", L"5.90", L"6.70", L"7.40", L"7.95", L"10.2", L"12.2" };
    static const wchar_t* const kWide[9]   = { L"6.60", L"8.85", L"12.65", L"14.25", L"15.85", L"18.25", L"19.85", L"23.05", L"23.85" };
    if (!wideBand && frameType < 8) return std::wstring(kNarrow[frameType]) + L" kbit/s";
    if (wideBand && frameType < 9)  return std::wstring(kWide[frameType]) + L" kbit/s";
    if (frameType == (wideBand ? 9u : 8u)) return L"Comfort noise (SID)";
    if (frameType == 15) return L"No data";
    return L"Reserved type " + std::to_wstring(frameType);
}

} // namespace DetailAmr

inline bool ParseAmrAudioDoc(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    struct Magic { const char* text; bool wideBand; bool multiChannel; };
    static const Magic kMagics[] = {
        { "#!AMR-WB_MC1.0\n", true,  true  },
        { "#!AMR_MC1.0\n",    false, true  },
        { "#!AMR-WB\n",       true,  false },
        { "#!AMR\n",          false, false },
    };
    const Magic* magic = nullptr;
    size_t pos = 0;
    for (const Magic& m : kMagics) {
        const size_t len = std::strlen(m.text);
        if (raw.size() >= len && std::memcmp(raw.data(), m.text, len) == 0) { magic = &m; pos = len; break; }
    }
    if (!magic) return false;

    uint32_t channels = 1;
    if (magic->multiChannel) {
        if (raw.size() < pos + 4) return false;
        channels = ::Explorer2::ByteIO::RdU32BE(raw.data() + pos) & 0x0Fu;
        if (channels == 0) return false;
        pos += 4;
    }

    uint64_t counts[16] = {};
    uint64_t frames = 0, badQuality = 0;
    const size_t audioStart = pos;
    while (pos < raw.size()) {
        const uint8_t toc = raw[pos];
        if ((toc & 0x83u) != 0) break; // the padding bits of a frame's first byte are zero
        const uint32_t type = (toc >> 3) & 15u;
        const uint32_t bytes = DetailAmr::FrameBytes(magic->wideBand, type);
        if (bytes > raw.size() - pos) break;
        if ((toc & 0x04u) == 0) ++badQuality;
        ++counts[type];
        ++frames;
        pos += bytes;
    }
    if (frames == 0) return false;

    const bool wholeFile = (out.sourceFileSize <= raw.size());
    const double durationSec = static_cast<double>(frames) * 0.020 / channels;
    const uint64_t audioBytes = pos - audioStart;

    SpreadsheetSheet sh;
    sh.name = L"AMR_Summary";
    sh.rows.push_back({ L"Property", L"Value" });
    sh.rows.push_back({ L"Codec", magic->wideBand ? L"AMR-WB (Adaptive Multi-Rate Wideband, G.722.2)" : L"AMR-NB (Adaptive Multi-Rate Narrowband)" });
    sh.rows.push_back({ L"Sample Rate", magic->wideBand ? L"16000 Hz" : L"8000 Hz" });
    sh.rows.push_back({ L"Channels", std::to_wstring(channels) });
    sh.rows.push_back({ L"Frames", std::to_wstring(frames) + L" (20 ms each)" });
    sh.rows.push_back({ L"Duration", DetailMediaAndScoreDoc::FormatDurationSec(durationSec) + (wholeFile ? L"" : L" in the part read") });
    if (durationSec > 0.0) {
        wchar_t rate[32];
        swprintf_s(rate, L"%.2f kbit/s", static_cast<double>(audioBytes) * 8.0 / durationSec / 1000.0);
        sh.rows.push_back({ L"Average Bit Rate", rate });
    }
    if (badQuality) sh.rows.push_back({ L"Frames marked as damaged", std::to_wstring(badQuality) });
    if (wholeFile && pos < raw.size()) {
        sh.rows.push_back({ L"Bytes after the last frame", std::to_wstring(raw.size() - pos) });
    }
    FinalizeSheetCols(sh);

    SpreadsheetSheet modes;
    modes.name = L"AMR_Modes";
    modes.rows.push_back({ L"Frame Type", L"Mode", L"Frames", L"Share" });
    for (uint32_t t = 0; t < 16; ++t) {
        if (counts[t] == 0) continue;
        wchar_t share[32];
        swprintf_s(share, L"%.1f %%", 100.0 * static_cast<double>(counts[t]) / static_cast<double>(frames));
        modes.rows.push_back({ std::to_wstring(t), DetailAmr::ModeName(magic->wideBand, t), std::to_wstring(counts[t]), share });
    }
    FinalizeSheetCols(modes);

    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = magic->wideBand ? L"AMR-WB Speech Audio (.awb)" : L"AMR Speech Audio (.amr)";
    out.sheets.push_back(std::move(sh));
    out.sheets.push_back(std::move(modes));
    out.valid = true;
    return true;
}

} // namespace Formats
