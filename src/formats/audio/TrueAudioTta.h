#pragma once
#include "../common/ApeTagCommon.h"
#include "../../Crc32.h"
// TrueAudioTta.h — True Audio lossless (.tta, "TTA1"): the 22-byte header with its CRC-32, the frames and the
// seek table they imply, the running time, and the ID3v2 tag in front and APEv2 tag at the end.
// Included after Mp3Audio.h, whose ID3v2 reader it uses.

namespace Formats {

inline bool ParseTrueAudioTtaDoc(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    using ::Explorer2::ByteIO::RdU16LE;
    using ::Explorer2::ByteIO::RdU32LE;

    std::vector<DetailMediaAndScoreDoc::Id3TagRow> id3Rows;
    const uint8_t id3Major = DetailMediaAndScoreDoc::ParseId3v2Tag(raw.data(), raw.size(), id3Rows);
    const uint64_t id3Bytes = id3Major ? DetailMediaAndScoreDoc::Id3v2TagTotalSize(raw.data(), raw.size()) : 0;
    if (id3Bytes >= raw.size() || raw.size() - id3Bytes < 22) return false;
    const uint8_t* p = raw.data() + static_cast<size_t>(id3Bytes);
    if (std::memcmp(p, "TTA1", 4) != 0) return false;

    const uint16_t format     = RdU16LE(p + 4);
    const uint16_t channels   = RdU16LE(p + 6);
    const uint16_t bits       = RdU16LE(p + 8);
    const uint32_t sampleRate = RdU32LE(p + 10);
    const uint32_t samples    = RdU32LE(p + 14);
    const uint32_t headerCrc  = RdU32LE(p + 18);
    if (format == 0 || format > 3 || channels == 0 || channels > 32 || bits < 8 || bits > 32 ||
        sampleRate == 0 || sampleRate > 768000 || samples == 0) {
        return false;
    }
    const bool crcOk = (::Explorer2::Checksum::Crc32(p, 18) == headerCrc);

    // A frame holds 256/245 of a second
    const uint32_t frameLen = static_cast<uint32_t>(256ULL * sampleRate / 245ULL);
    const uint32_t frames = frameLen ? (samples / frameLen + ((samples % frameLen) ? 1u : 0u)) : 0u;
    const uint64_t seekTableBytes = (static_cast<uint64_t>(frames) + 1u) * 4u;
    const double durationSec = static_cast<double>(samples) / sampleRate;
    const uint64_t pcmBytes = static_cast<uint64_t>(samples) * channels * ((bits + 7u) / 8u);

    SourceBytes source(raw, out);
    const uint64_t fileSize = source.Size();

    SpreadsheetSheet tagSh;
    tagSh.name = L"TTA_Tags";
    tagSh.rows.push_back({ L"Tag Key", L"Value" });
    const uint64_t apeTagBytes = ApeTag::AppendApeV2Items(source, fileSize, tagSh);
    for (const auto& r : id3Rows) tagSh.rows.push_back({ L"ID3v2 " + r.label, r.value });

    SpreadsheetSheet sh;
    sh.name = L"TTA_Summary";
    sh.rows.push_back({ L"Property", L"Value" });
    sh.rows.push_back({ L"Audio Format", format == 1 ? L"PCM, lossless" : (format == 2 ? L"DTS" : L"IEEE float, lossless") });
    sh.rows.push_back({ L"Sample Rate", std::to_wstring(sampleRate) + L" Hz" });
    sh.rows.push_back({ L"Channels", std::to_wstring(channels) });
    sh.rows.push_back({ L"Bits per Sample", std::to_wstring(bits) });
    sh.rows.push_back({ L"Samples per Channel", std::to_wstring(samples) });
    sh.rows.push_back({ L"Duration", DetailMediaAndScoreDoc::FormatDurationSec(durationSec) });
    sh.rows.push_back({ L"Frames", std::to_wstring(frames) + L" (" + std::to_wstring(frameLen) + L" samples each)" });
    sh.rows.push_back({ L"Seek Table", std::to_wstring(seekTableBytes) + L" bytes" });
    sh.rows.push_back({ L"Header CRC-32", crcOk ? L"Correct" : L"Does not match the header" });
    sh.rows.push_back({ L"Uncompressed Audio", PathUtils::FormatByteSize(pcmBytes) });
    if (pcmBytes > 0 && fileSize > 0) {
        wchar_t ratio[32];
        swprintf_s(ratio, L"%.1f %%", 100.0 * static_cast<double>(fileSize) / static_cast<double>(pcmBytes));
        sh.rows.push_back({ L"Compressed to", ratio });
    }
    if (id3Major) sh.rows.push_back({ L"ID3v2 Tag", L"v2." + std::to_wstring(id3Major) + L", " + std::to_wstring(id3Bytes) + L" bytes in front" });
    if (apeTagBytes > 0) sh.rows.push_back({ L"APEv2 Tag", std::to_wstring(apeTagBytes) + L" bytes at the end" });
    FinalizeSheetCols(sh);

    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = L"True Audio (.tta \u2014 " + std::to_wstring(sampleRate) + L" Hz, " + std::to_wstring(bits) + L"-bit)";
    if (!source.ReadFailed()) out.sourceReadFully = true;
    out.sheets.push_back(std::move(sh));
    if (tagSh.rows.size() > 1) { FinalizeSheetCols(tagSh); out.sheets.push_back(std::move(tagSh)); }
    out.valid = true;
    return true;
}

} // namespace Formats
