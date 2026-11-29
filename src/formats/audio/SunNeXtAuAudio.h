#pragma once
// SunNeXtAuAudio.h — Sun Microsystems / NeXT Audio Container (.au / .snd — ".snd") Inspector

namespace Formats {

inline bool ParseSunNeXtAuAudio(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    if (raw.size() < 24u || std::memcmp(raw.data(), ".snd", 4) != 0) return false;

    const uint32_t dataOff  = ByteIO::RdU32BE(raw.data() + 4u);
    const uint32_t dataSize = ByteIO::RdU32BE(raw.data() + 8u);
    const uint32_t encoding = ByteIO::RdU32BE(raw.data() + 12u);
    const uint32_t rate     = ByteIO::RdU32BE(raw.data() + 16u);
    const uint32_t channels = ByteIO::RdU32BE(raw.data() + 20u);

    if (dataOff < 24u || dataOff > raw.size()) return false;
    if (rate == 0u || rate > 10000000u || channels == 0u || channels > 256u) return false;

    const wchar_t* encName = nullptr;
    uint32_t bitsPerSample = 0u;
    switch (encoding) {
    case 1u:  encName = L"8-bit G.711 ITU u-Law";     bitsPerSample = 8u;  break;
    case 2u:  encName = L"8-bit Signed Linear PCM";   bitsPerSample = 8u;  break;
    case 3u:  encName = L"16-bit Big-Endian PCM";     bitsPerSample = 16u; break;
    case 4u:  encName = L"24-bit Big-Endian PCM";     bitsPerSample = 24u; break;
    case 5u:  encName = L"32-bit Big-Endian PCM";     bitsPerSample = 32u; break;
    case 6u:  encName = L"32-bit IEEE Floating-Point";bitsPerSample = 32u; break;
    case 7u:  encName = L"64-bit IEEE Double-Float";  bitsPerSample = 64u; break;
    case 23u: encName = L"4-bit CCITT G.721 ADPCM";   bitsPerSample = 4u;  break;
    case 27u: encName = L"8-bit G.711 ITU A-Law";     bitsPerSample = 8u;  break;
    default:  return false;
    }

    const uint64_t availBytes = raw.size() - dataOff;
    const uint64_t audioBytes = (dataSize == 0xFFFFFFFFu || dataSize > availBytes) ? availBytes : dataSize;
    const double bytesPerSec  = (static_cast<double>(rate) * channels * bitsPerSample) / 8.0;
    const double durationSec  = (bytesPerSec > 0.0) ? (static_cast<double>(audioBytes) / bytesPerSec) : 0.0;

    std::wstring annotation;
    if (dataOff > 24u) {
        const size_t annMax = std::min<size_t>(dataOff - 24u, 512u);
        size_t annLen = 0u;
        while (annLen < annMax && raw[24u + annLen] != 0u) ++annLen;
        if (annLen > 0u) {
            annotation = PathUtils::Trim(PathUtils::Utf8ToWide(
                std::string_view(reinterpret_cast<const char*>(raw.data() + 24u), annLen)));
        }
    }

    SpreadsheetSheet sh;
    sh.name = L"AU_Audio_Summary";
    sh.rows.push_back({ L"Property", L"Value" });
    sh.rows.push_back({ L"Encoding", encName });
    sh.rows.push_back({ L"Sample Rate", std::to_wstring(rate) + L" Hz" });
    sh.rows.push_back({ L"Channels", std::to_wstring(channels) });
    sh.rows.push_back({ L"Bits per Sample", std::to_wstring(bitsPerSample) });
    sh.rows.push_back({ L"Data Offset", std::to_wstring(dataOff) + L" bytes" });
    sh.rows.push_back({ L"Audio Payload", (dataSize == 0xFFFFFFFFu) ? (L"Streaming (" + std::to_wstring(audioBytes) + L" B in file)")
                                                                    : (std::to_wstring(audioBytes) + L" bytes") });
    if (durationSec > 0.0) {
        wchar_t dbuf[48]{};
        swprintf_s(dbuf, L"%.3f s", durationSec);
        sh.rows.push_back({ L"Duration", dbuf });
    }
    if (!annotation.empty()) {
        sh.rows.push_back({ L"Annotation", annotation });
    }

    FinalizeSheetCols(sh);
    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = std::wstring(L"Sun / NeXT Audio (.au — ") + encName + L")";
    out.sheets.push_back(std::move(sh));
    out.valid = true;
    return true;
}

} // namespace Formats
