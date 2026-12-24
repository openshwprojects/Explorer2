#pragma once
#include "../common/ApeTagCommon.h"
// MonkeysAudioApe.h — Monkey's Audio lossless ("MAC ", .ape): the descriptor and header of files written by
// version 3.98 and later, the single header of older ones, the running time, the compression achieved, and
// the APEv2 tag at the end (an ID3v2 tag in front is read as well). Included after Mp3Audio.h.

namespace Formats {
namespace DetailMonkeysAudio {

inline const wchar_t* CompressionLevelName(uint16_t level) {
    switch (level) {
        case 1000: return L"Fast";
        case 2000: return L"Normal";
        case 3000: return L"High";
        case 4000: return L"Extra High";
        case 5000: return L"Insane";
        default:   return L"Unknown level";
    }
}

} // namespace DetailMonkeysAudio

inline bool ParseMonkeysAudioApeDoc(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    using ::Explorer2::ByteIO::RdU16LE;
    using ::Explorer2::ByteIO::RdU32LE;

    std::vector<DetailMediaAndScoreDoc::Id3TagRow> id3Rows;
    const uint8_t id3Major = DetailMediaAndScoreDoc::ParseId3v2Tag(raw.data(), raw.size(), id3Rows);
    const uint64_t id3Bytes = id3Major ? DetailMediaAndScoreDoc::Id3v2TagTotalSize(raw.data(), raw.size()) : 0;
    if (id3Bytes >= raw.size() || raw.size() - id3Bytes < 32) return false;
    const uint8_t* p = raw.data() + static_cast<size_t>(id3Bytes);
    const size_t avail = raw.size() - static_cast<size_t>(id3Bytes);
    if (std::memcmp(p, "MAC ", 4) != 0) return false;

    const uint16_t version = RdU16LE(p + 4);
    uint16_t level = 0, formatFlags = 0, bits = 0, channels = 0;
    uint32_t blocksPerFrame = 0, finalFrameBlocks = 0, totalFrames = 0, sampleRate = 0;
    uint32_t seekTableBytes = 0, wavHeaderBytes = 0, terminatingBytes = 0;
    uint64_t frameDataBytes = 0;
    std::wstring md5;

    if (version >= 3980) {
        const uint32_t descriptorBytes = RdU32LE(p + 8);
        if (avail < 52 || descriptorBytes < 52 || descriptorBytes > 4096 || avail - 24 < descriptorBytes) return false;
        seekTableBytes   = RdU32LE(p + 16);
        wavHeaderBytes   = RdU32LE(p + 20);
        frameDataBytes   = (static_cast<uint64_t>(RdU32LE(p + 28)) << 32) | RdU32LE(p + 24);
        terminatingBytes = RdU32LE(p + 32);
        md5 = DetailStructuredDataDoc::HexBytes(p + 36, 16, 16);
        const uint8_t* h = p + descriptorBytes;
        level            = RdU16LE(h + 0);
        formatFlags      = RdU16LE(h + 2);
        blocksPerFrame   = RdU32LE(h + 4);
        finalFrameBlocks = RdU32LE(h + 8);
        totalFrames      = RdU32LE(h + 12);
        bits             = RdU16LE(h + 16);
        channels         = RdU16LE(h + 18);
        sampleRate       = RdU32LE(h + 20);
    } else {
        level            = RdU16LE(p + 6);
        formatFlags      = RdU16LE(p + 8);
        channels         = RdU16LE(p + 10);
        sampleRate       = RdU32LE(p + 12);
        wavHeaderBytes   = RdU32LE(p + 16);
        terminatingBytes = RdU32LE(p + 20);
        totalFrames      = RdU32LE(p + 24);
        finalFrameBlocks = RdU32LE(p + 28);
        bits = (formatFlags & 0x01u) ? 8 : ((formatFlags & 0x08u) ? 24 : 16);
        blocksPerFrame = (version >= 3950) ? 73728u * 4u
                       : ((version >= 3900 || (version >= 3800 && level == 4000)) ? 73728u : 9216u);
    }
    if (channels == 0 || channels > 32 || sampleRate == 0 || sampleRate > 768000 || blocksPerFrame == 0 ||
        (bits != 8 && bits != 16 && bits != 24 && bits != 32) || finalFrameBlocks > blocksPerFrame ||
        level == 0 || level > 9000 || (level % 1000) != 0) {
        return false;
    }

    const uint64_t totalBlocks = (totalFrames == 0) ? 0 : (static_cast<uint64_t>(totalFrames - 1) * blocksPerFrame + finalFrameBlocks);
    const double durationSec = static_cast<double>(totalBlocks) / sampleRate;
    const uint64_t pcmBytes = totalBlocks * channels * (bits / 8u);

    SourceBytes source(raw, out);
    const uint64_t fileSize = source.Size();

    SpreadsheetSheet tagSh;
    tagSh.name = L"APE_Tags";
    tagSh.rows.push_back({ L"Tag Key", L"Value" });
    const uint64_t apeTagBytes = ApeTag::AppendApeV2Items(source, fileSize, tagSh);
    for (const auto& r : id3Rows) tagSh.rows.push_back({ L"ID3v2 " + r.label, r.value });

    wchar_t verBuf[32];
    swprintf_s(verBuf, L"%u.%02u", static_cast<unsigned>(version / 1000u), static_cast<unsigned>((version % 1000u) / 10u));

    SpreadsheetSheet sh;
    sh.name = L"APE_Summary";
    sh.rows.push_back({ L"Property", L"Value" });
    sh.rows.push_back({ L"File Format Version", std::wstring(verBuf) + (version >= 3980 ? L" (descriptor + header)" : L" (single header)") });
    sh.rows.push_back({ L"Compression Level", std::wstring(DetailMonkeysAudio::CompressionLevelName(level)) + L" (" + std::to_wstring(level) + L")" });
    sh.rows.push_back({ L"Sample Rate", std::to_wstring(sampleRate) + L" Hz" });
    sh.rows.push_back({ L"Channels", std::to_wstring(channels) });
    sh.rows.push_back({ L"Bits per Sample", std::to_wstring(bits) });
    sh.rows.push_back({ L"Frames", std::to_wstring(totalFrames) + L" (" + std::to_wstring(blocksPerFrame) + L" samples each, " +
                                   std::to_wstring(finalFrameBlocks) + L" in the last)" });
    sh.rows.push_back({ L"Samples per Channel", std::to_wstring(totalBlocks) });
    sh.rows.push_back({ L"Duration", DetailMediaAndScoreDoc::FormatDurationSec(durationSec) });
    sh.rows.push_back({ L"Uncompressed Audio", PathUtils::FormatByteSize(pcmBytes) });
    if (frameDataBytes > 0) {
        sh.rows.push_back({ L"Compressed Audio", PathUtils::FormatByteSize(frameDataBytes) });
    }
    if (pcmBytes > 0 && fileSize > 0) {
        wchar_t ratio[32];
        swprintf_s(ratio, L"%.1f %%", 100.0 * static_cast<double>(frameDataBytes > 0 ? frameDataBytes : fileSize) / static_cast<double>(pcmBytes));
        sh.rows.push_back({ L"Compressed to", ratio });
    }
    if (seekTableBytes > 0) sh.rows.push_back({ L"Seek Table", std::to_wstring(seekTableBytes / 4u) + L" entries" });
    if (wavHeaderBytes > 0) sh.rows.push_back({ L"Stored WAV Header", std::to_wstring(wavHeaderBytes) + L" bytes" });
    if (terminatingBytes > 0) sh.rows.push_back({ L"Stored WAV Trailer", std::to_wstring(terminatingBytes) + L" bytes" });
    if (!md5.empty()) sh.rows.push_back({ L"MD5 of the File", md5 });
    if (id3Major) sh.rows.push_back({ L"ID3v2 Tag", L"v2." + std::to_wstring(id3Major) + L", " + std::to_wstring(id3Bytes) + L" bytes in front" });
    if (apeTagBytes > 0) sh.rows.push_back({ L"APEv2 Tag", std::to_wstring(apeTagBytes) + L" bytes, " + std::to_wstring(tagSh.rows.size() - 1 - id3Rows.size()) + L" items" });
    FinalizeSheetCols(sh);

    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = std::wstring(L"Monkey's Audio (.ape \u2014 ") + DetailMonkeysAudio::CompressionLevelName(level) + L")";
    if (!source.ReadFailed()) out.sourceReadFully = true;
    out.sheets.push_back(std::move(sh));
    if (tagSh.rows.size() > 1) { FinalizeSheetCols(tagSh); out.sheets.push_back(std::move(tagSh)); }
    out.valid = true;
    return true;
}

} // namespace Formats
