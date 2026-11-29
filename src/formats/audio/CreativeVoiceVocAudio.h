#pragma once
// CreativeVoiceVocAudio.h — Creative Labs Sound Blaster Voice (.voc — "Creative Voice File\x1A") Inspector

namespace Formats {

namespace DetailCreativeVoc {

inline const wchar_t* VocCodecName(uint16_t codec) noexcept {
    switch (codec) {
    case 0x0000u: return L"8-bit Unsigned PCM";
    case 0x0001u: return L"4-bit Creative ADPCM";
    case 0x0002u: return L"2.6-bit Creative ADPCM";
    case 0x0003u: return L"2-bit Creative ADPCM";
    case 0x0004u: return L"16-bit Signed PCM";
    case 0x0006u: return L"8-bit G.711 A-Law";
    case 0x0007u: return L"8-bit G.711 u-Law";
    case 0x0200u: return L"4-bit Creative ADPCM (v1.20)";
    default:      return L"Creative Codec";
    }
}

} // namespace DetailCreativeVoc

inline bool ParseCreativeVoiceVocAudio(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    static constexpr char kVocMagic[20] = {
        'C','r','e','a','t','i','v','e',' ','V','o','i','c','e',' ','F','i','l','e', 0x1A
    };
    if (raw.size() < 27u || std::memcmp(raw.data(), kVocMagic, 20) != 0) return false;

    const uint16_t dataOff = ByteIO::RdU16LE(raw.data() + 20u);
    const uint16_t ver     = ByteIO::RdU16LE(raw.data() + 22u);
    const uint16_t chk     = ByteIO::RdU16LE(raw.data() + 24u);
    // Sound Blaster VOC validity checksum: (~version + 0x1234) & 0xFFFF
    const uint16_t expectedChk = static_cast<uint16_t>((~static_cast<uint32_t>(ver) + 0x1234u) & 0xFFFFu);
    if (dataOff < 26u || dataOff >= raw.size() || chk != expectedChk) return false;

    SpreadsheetSheet blkSh;
    blkSh.name = L"VOC_Blocks";
    blkSh.rows.push_back({ L"#", L"Block Type", L"Payload Bytes", L"Details" });

    uint32_t sampleRate = 0u;
    uint32_t channels   = 1u;
    uint16_t codecId    = 0u;
    double totalSec     = 0.0;

    size_t pos = dataOff;
    size_t blkIdx = 0u;
    while (pos < raw.size() && blkIdx < 4096u) {
        const uint8_t bType = raw[pos++];
        if (bType == 0u) {
            blkSh.rows.push_back({ std::to_wstring(++blkIdx), L"0: Terminator", L"0", L"End of voice stream" });
            break;
        }
        if (raw.size() - pos < 3u) return false;
        const uint32_t bSize = static_cast<uint32_t>(raw[pos]) |
                               (static_cast<uint32_t>(raw[pos + 1u]) << 8) |
                               (static_cast<uint32_t>(raw[pos + 2u]) << 16);
        pos += 3u;
        if (bSize > raw.size() - pos) return false;
        const uint8_t* bp = raw.data() + pos;

        std::wstring typeName, det;
        if (bType == 1u && bSize >= 2u) {
            typeName = L"1: Sound Data";
            const uint8_t freqDiv = bp[0u];
            codecId = bp[1u];
            if (freqDiv != 255u) sampleRate = 1000000u / (256u - freqDiv);
            const size_t audioBytes = bSize - 2u;
            if (sampleRate > 0u && codecId == 0u) {
                totalSec += static_cast<double>(audioBytes) / (static_cast<double>(sampleRate) * channels);
            }
            det = std::to_wstring(sampleRate) + L" Hz, " + DetailCreativeVoc::VocCodecName(codecId);
        } else if (bType == 2u) {
            typeName = L"2: Sound Continue";
            if (sampleRate > 0u && codecId == 0u) {
                totalSec += static_cast<double>(bSize) / (static_cast<double>(sampleRate) * channels);
            }
        } else if (bType == 3u && bSize >= 3u) {
            typeName = L"3: Silence";
            const uint16_t silSamples = ByteIO::RdU16LE(bp) + 1u;
            const uint32_t sr = (bp[2u] != 255u) ? (1000000u / (256u - bp[2u])) : sampleRate;
            if (sr > 0u) totalSec += static_cast<double>(silSamples) / sr;
            det = std::to_wstring(silSamples) + L" samples";
        } else if (bType == 5u) {
            typeName = L"5: ASCII Comment";
            size_t sl = 0u;
            while (sl < bSize && bp[sl] != 0u && sl < 256u) ++sl;
            det = PathUtils::Utf8ToWide(std::string_view(reinterpret_cast<const char*>(bp), sl));
        } else if (bType == 8u && bSize >= 4u) {
            typeName = L"8: Extended Info";
            const uint16_t timeConst = ByteIO::RdU16LE(bp);
            channels = (bp[3u] == 1u) ? 2u : 1u;
            if (timeConst < 65535u) sampleRate = 256000000u / (channels * (65536u - timeConst));
            det = std::to_wstring(channels) + L" ch";
        } else if (bType == 9u && bSize >= 12u) {
            typeName = L"9: Sound Data (v1.20)";
            sampleRate = ByteIO::RdU32LE(bp + 0u);
            const uint8_t bps = bp[4u];
            channels = std::max<uint8_t>(1u, bp[5u]);
            codecId  = ByteIO::RdU16LE(bp + 6u);
            const size_t audioBytes = bSize - 12u;
            const size_t bytesPerFrame = std::max<size_t>(1u, (static_cast<size_t>(bps) * channels) / 8u);
            if (sampleRate > 0u) totalSec += static_cast<double>(audioBytes / bytesPerFrame) / sampleRate;
            det = std::to_wstring(sampleRate) + L" Hz, " + std::to_wstring(bps) + L"-bit, " +
                  std::to_wstring(channels) + L" ch, " + DetailCreativeVoc::VocCodecName(codecId);
        } else {
            typeName = L"Block " + std::to_wstring(bType);
        }

        blkSh.rows.push_back({ std::to_wstring(++blkIdx), std::move(typeName), std::to_wstring(bSize), std::move(det) });
        pos += bSize;
    }

    if (blkIdx == 0u) return false;

    SpreadsheetSheet sumSh;
    sumSh.name = L"VOC_Summary";
    sumSh.rows.push_back({ L"Property", L"Value" });
    wchar_t vBuf[32]{};
    swprintf_s(vBuf, L"%u.%02u", ver >> 8, ver & 0xFFu);
    sumSh.rows.push_back({ L"Format Version", vBuf });
    sumSh.rows.push_back({ L"Audio Codec", DetailCreativeVoc::VocCodecName(codecId) });
    if (sampleRate > 0u) sumSh.rows.push_back({ L"Sample Rate", std::to_wstring(sampleRate) + L" Hz" });
    sumSh.rows.push_back({ L"Channels", std::to_wstring(channels) });
    if (totalSec > 0.0) {
        wchar_t dBuf[48]{};
        swprintf_s(dBuf, L"%.3f s", totalSec);
        sumSh.rows.push_back({ L"Estimated Duration", dBuf });
    }

    FinalizeSheetCols(sumSh);
    FinalizeSheetCols(blkSh);
    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = L"Creative Voice Audio (.voc v" + std::wstring(vBuf) + L")";
    out.sheets.push_back(std::move(sumSh));
    out.sheets.push_back(std::move(blkSh));
    out.valid = true;
    return true;
}

} // namespace Formats
