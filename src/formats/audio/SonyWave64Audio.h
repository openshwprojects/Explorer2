#pragma once
// SonyWave64Audio.h — Sonic Foundry / Sony Wave64 64-bit GUID Audio Container (.w64) Inspector

namespace Formats {

inline bool ParseSonyWave64Audio(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    // 40-byte root: riff GUID (16B) + fileSize (u64le) + wave GUID (16B)
    static constexpr uint8_t kW64RiffGuid[16] = {
        'r','i','f','f', 0x2Eu,0x91u,0xCFu,0x11u, 0xA5u,0xD6u,0x28u,0xDBu,0x04u,0xC1u,0x00u,0x00u
    };
    static constexpr uint8_t kW64WaveGuid[16] = {
        'w','a','v','e', 0xF3u,0xACu,0xD3u,0x11u, 0x8Cu,0xD1u,0x00u,0xC0u,0x4Fu,0x8Eu,0xDBu,0x8Au
    };
    if (raw.size() < 64u ||
        std::memcmp(raw.data() + 0u,  kW64RiffGuid, 16) != 0 ||
        std::memcmp(raw.data() + 24u, kW64WaveGuid, 16) != 0)
    {
        return false;
    }

    const uint64_t declaredSize = ByteIO::RdU64LE(raw.data() + 16u);
    if (declaredSize < 40ULL) return false;

    SpreadsheetSheet ckSh;
    ckSh.name = L"Wave64_Chunks";
    ckSh.rows.push_back({ L"#", L"Chunk GUID / Tag", L"Offset", L"Chunk Size (Bytes)" });

    bool sawFmt = false;
    uint16_t formatTag = 0u, channels = 0u, blockAlign = 0u, bitsPerSample = 0u;
    uint32_t sampleRate = 0u;
    uint64_t dataPayloadBytes = 0ULL;
    uint64_t factFrames = 0ULL;

    size_t pos = 40u;
    size_t ckIdx = 0u;
    while (raw.size() - pos >= 24u && ckIdx < 1024u) {
        const uint8_t* gp = raw.data() + pos;
        const uint64_t ckSz = ByteIO::RdU64LE(gp + 16u);
        if (ckSz < 24ULL) break;

        // First 4 bytes of standard Wave64 GUIDs are printable ASCII ("fmt ", "data", "fact", "levl", "junk", "bext")
        std::string tag4;
        bool printable4 = true;
        for (int i = 0; i < 4; ++i) {
            if (gp[i] < 0x20u || gp[i] > 0x7Eu) { printable4 = false; break; }
            tag4.push_back(static_cast<char>(gp[i]));
        }
        std::wstring guidLabel = printable4 ? PathUtils::Utf8ToWide(tag4) : DetailStructuredDataDoc::HexBytes(gp, 16u, 16u);
        ckSh.rows.push_back({ std::to_wstring(++ckIdx), guidLabel, std::to_wstring(pos), std::to_wstring(ckSz) });

        const size_t availBody = (ckSz - 24ULL <= raw.size() - pos - 24u)
            ? static_cast<size_t>(ckSz - 24ULL)
            : (raw.size() - pos - 24u);
        const uint8_t* body = gp + 24u;

        if (tag4 == "fmt " && availBody >= 16u) {
            sawFmt        = true;
            formatTag     = ByteIO::RdU16LE(body + 0u);
            channels      = ByteIO::RdU16LE(body + 2u);
            sampleRate    = ByteIO::RdU32LE(body + 4u);
            blockAlign    = ByteIO::RdU16LE(body + 12u);
            bitsPerSample = ByteIO::RdU16LE(body + 14u);
            if (formatTag == 0xFFFEu && availBody >= 40u) {
                formatTag = ByteIO::RdU16LE(body + 24u); // WAVEFORMATEXTENSIBLE SubFormat low16
            }
        } else if (tag4 == "data") {
            dataPayloadBytes = ckSz - 24ULL;
        } else if (tag4 == "fact" && availBody >= 8u) {
            factFrames = ByteIO::RdU64LE(body);
        }

        // Wave64 chunks are padded to 8-byte alignment
        const uint64_t aligned = (ckSz + 7ULL) & ~7ULL;
        if (aligned > raw.size() - pos) break;
        pos += static_cast<size_t>(aligned);
    }

    if (!sawFmt || channels == 0u || sampleRate == 0u) return false;

    const wchar_t* codecStr = (formatTag == 1u) ? L"Linear PCM"
                            : (formatTag == 3u) ? L"IEEE 754 Float"
                            : (formatTag == 6u) ? L"ITU G.711 A-Law"
                            : (formatTag == 7u) ? L"ITU G.711 u-Law" : L"Compressed / Custom";
    const uint64_t totalFrames = (factFrames > 0ULL) ? factFrames
        : ((blockAlign > 0u) ? (dataPayloadBytes / blockAlign) : 0ULL);
    const double durationSec = static_cast<double>(totalFrames) / static_cast<double>(sampleRate);

    SpreadsheetSheet sumSh;
    sumSh.name = L"Wave64_Summary";
    sumSh.rows.push_back({ L"Property", L"Value" });
    sumSh.rows.push_back({ L"Audio Encoding", codecStr });
    sumSh.rows.push_back({ L"Sample Rate", std::to_wstring(sampleRate) + L" Hz" });
    sumSh.rows.push_back({ L"Channels", std::to_wstring(channels) });
    sumSh.rows.push_back({ L"Bits per Sample", std::to_wstring(bitsPerSample) });
    sumSh.rows.push_back({ L"Total Sample Frames", std::to_wstring(totalFrames) });
    sumSh.rows.push_back({ L"Audio Data Payload", std::to_wstring(dataPayloadBytes) + L" bytes" });
    if (durationSec > 0.0) {
        wchar_t dbuf[48]{};
        swprintf_s(dbuf, L"%.3f s", durationSec);
        sumSh.rows.push_back({ L"Duration", dbuf });
    }

    FinalizeSheetCols(sumSh);
    FinalizeSheetCols(ckSh);
    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = std::wstring(L"Sony Wave64 Audio (.w64 — ") + codecStr + L")";
    out.sheets.push_back(std::move(sumSh));
    out.sheets.push_back(std::move(ckSh));
    out.valid = true;
    return true;
}

} // namespace Formats
